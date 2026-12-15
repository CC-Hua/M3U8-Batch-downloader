#include "aria2_client.h"
#include "http_client.h"

static std::wstring QuotePath(const std::wstring& s) {
    return L"\"" + s + L"\"";
}

static bool ReadJsonStringAt(const std::string& body, size_t p, std::wstring& out) {
    if (p >= body.size()) return false;
    std::string s;
    while (p < body.size()) {
        char c = body[p++];
        if (c == '"') break;
        if (c == '\\' && p < body.size()) {
            char e = body[p++];
            if (e == 'n') s.push_back('\n');
            else if (e == 'r') s.push_back('\r');
            else if (e == 't') s.push_back('\t');
            else if (e == 'u') {
                // 这里只解析常见的 BMP 转义；aria2 状态/路径通常直接返回 UTF-8。
                if (p + 4 <= body.size()) {
                    unsigned int cp = (unsigned int)strtoul(body.substr(p, 4).c_str(), nullptr, 16);
                    p += 4;
                    if (cp < 0x80) s.push_back((char)cp);
                    else {
                        wchar_t wbuf[2] = { (wchar_t)cp, 0 };
                        s += WideToUtf8(std::wstring(wbuf));
                    }
                }
            } else s.push_back(e);
        } else s.push_back(c);
    }
    out = Utf8ToWide(s);
    return true;
}

static bool FindJsonString(const std::string& body, const std::string& key, std::wstring& out) {
    std::string needle = "\"" + key + "\":\"";
    size_t p = body.find(needle);
    if (p == std::string::npos) return false;
    return ReadJsonStringAt(body, p + needle.size(), out);
}

static bool FindJsonStringLast(const std::string& body, const std::string& key, std::wstring& out) {
    std::string needle = "\"" + key + "\":\"";
    size_t p = body.rfind(needle);
    if (p == std::string::npos) return false;
    return ReadJsonStringAt(body, p + needle.size(), out);
}

static int64_t FindJsonInt64(const std::string& body, const std::string& key) {
    std::string needle = "\"" + key + "\":";
    size_t p = body.find(needle);
    if (p == std::string::npos) return -1;
    p += needle.size();
    if (p < body.size() && body[p] == '"') ++p;
    size_t end = p;
    while (end < body.size() && body[end] >= '0' && body[end] <= '9') ++end;
    if (end == p) return -1;
    return _strtoi64(body.substr(p, end - p).c_str(), nullptr, 10);
}

Aria2Client& Aria2Client::Inst() {
    static Aria2Client c;
    return c;
}

bool Aria2Client::Call(const std::string& method, const std::string& params, std::string& body, std::wstring& err) {
    Guard lk(mu_);
    if (rpcUrl_.empty()) { err = L"aria2 RPC 地址为空"; return false; }
    std::string req = "{\"jsonrpc\":\"2.0\",\"id\":\"m3u8\",\"method\":\"" + method + "\",\"params\":" + params + "}";
    HttpResult r;
    if (!HttpPostJson(rpcUrl_, req, r, err)) return false;
    if (r.status != 200) {
        err = L"aria2 RPC HTTP 状态 " + std::to_wstring(r.status);
        return false;
    }
    if (r.body.find("\"error\"") != std::string::npos) {
        std::wstring msg;
        if (FindJsonString(r.body, "message", msg) && !msg.empty()) err = L"aria2：" + msg;
        else err = L"aria2 RPC 返回错误";
        return false;
    }
    body = r.body;
    return true;
}

bool Aria2Client::StartOnPort(int port, std::wstring& err) {
    std::wstring exe = JoinPath(exeDir_, L"aria2c.exe");
    std::wstring conf = JoinPath(exeDir_, L"aria2.conf");
    if (!FileExists(exe)) { err = L"未找到 aria2c.exe"; return false; }
    if (!FileExists(conf)) { err = L"未找到 aria2.conf"; return false; }

    rpcUrl_ = L"http://127.0.0.1:" + std::to_wstring(port) + L"/jsonrpc";
    std::wstring cmd = QuotePath(exe) + L" --conf-path=" + QuotePath(conf) +
        L" --enable-rpc=true --rpc-listen-all=false --rpc-listen-port=" + std::to_wstring(port) +
        L" --max-concurrent-downloads=" + std::to_wstring(maxConcurrent_.load()) + L" --stop-with-process=" + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring work = exeDir_;
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, work.c_str(), &si, &pi)) {
        err = L"启动 aria2c 失败";
        return false;
    }

    bool ready = false;
    for (int i = 0; i < 20; ++i) {
        Sleep(50);
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) break;
        std::string body;
        std::wstring ce;
        if (Call("aria2.getVersion", "[]", body, ce) && body.find("\"result\"") != std::string::npos) {
            ready = true;
            break;
        }
        err = ce.empty() ? L"aria2 RPC 未就绪" : ce;
    }
    if (!ready) {
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 1000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        rpcUrl_.clear();
        return false;
    }
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    processId_ = pi.dwProcessId;
    port_ = port;
    available_ = true;
    return true;
}

bool Aria2Client::Start(const std::wstring& exeDir) {
    if (available_.load()) return true;
    Stop();
    exeDir_ = exeDir;
    if (!FileExists(JoinPath(exeDir_, L"aria2c.exe"))) {
        Logger::Inst().Line(L"aria2c.exe 不存在，使用内置下载");
        return false;
    }
    std::wstring err;
    for (int port = 16800; port <= 16809; ++port) {
        if (StartOnPort(port, err)) {
            Logger::Inst().Line(L"aria2c 已启动，RPC端口：" + std::to_wstring(port));
            return true;
        }
    }
    rpcUrl_.clear();
    available_ = false;
    Logger::Inst().Line(L"aria2c 启动失败，使用内置下载" + (err.empty() ? L"" : L"：" + err));
    return false;
}

void Aria2Client::SetMaxConcurrentDownloads(int n) {
    n = std::max(1, std::min(n, 256));
    maxConcurrent_ = n;
    if (!available_.load()) return;
    std::string body;
    std::wstring err;
    std::string params = "[{\"max-concurrent-downloads\":\"" + std::to_string(n) + "\"}]";
    if (!Call("aria2.changeGlobalOption", params, body, err)) {
        Logger::Inst().Line(L"aria2 并发参数更新失败：" + err);
    }
}

bool Aria2Client::ForceRemove(const std::wstring& gid) {
    if (gid.empty()) return false;
    std::string body;
    std::wstring err;
    return Call("aria2.forceRemove", "[" + JsonUtf8String(gid) + "]", body, err);
}

bool Aria2Client::TellStatus(const std::wstring& gid, std::wstring& status, int& completed, int64_t& total, std::wstring& err) {
    std::string body;
    if (!Call("aria2.tellStatus", "[" + JsonUtf8String(gid) + "]", body, err)) return false;
    if (!FindJsonStringLast(body, "status", status)) { err = L"aria2 状态为空"; return false; }
    int64_t comp = FindJsonInt64(body, "completedLength");
    int64_t tot = FindJsonInt64(body, "totalLength");
    completed = comp < 0 ? 0 : (int)comp;
    total = tot;
    return true;
}

bool Aria2Client::Download(const std::wstring& url,
                           const std::wstring& fullPath,
                           const std::vector<std::wstring>& headers,
                           const std::wstring& proxy,
                           std::function<void(int)> progress,
                           std::function<void(int64_t)> bytes,
                           std::function<bool()> canceled,
                           std::wstring& err) {
    if (!available_.load()) { err = L"aria2 不可用"; return false; }
    if (url.rfind(L"http://", 0) != 0 && url.rfind(L"https://", 0) != 0) { err = L"aria2 不支持该链接"; return false; }
    size_t slash = fullPath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) { err = L"输出路径无效"; return false; }
    std::wstring dir = fullPath.substr(0, slash);
    std::wstring file = fullPath.substr(slash + 1);
    EnsureDir(dir);

    std::string opts = "{\"dir\":" + JsonUtf8String(dir) +
        ",\"out\":" + JsonUtf8String(file) +
        ",\"allow-overwrite\":\"true\",\"auto-file-renaming\":\"false\"" +
        ",\"file-allocation\":\"falloc\",\"continue\":\"true\"" +
        ",\"split\":\"5\",\"max-connection-per-server\":\"1\"" +
        ",\"max-tries\":\"5\",\"retry-wait\":\"0\"" +
        ",\"check-certificate\":\"false\"";
    if (!headers.empty()) {
        opts += ",\"header\":[";
        for (size_t i = 0; i < headers.size(); ++i) {
            if (i) opts += ",";
            opts += JsonUtf8String(headers[i]);
        }
        opts += "]";
    }
    if (!proxy.empty()) opts += ",\"all-proxy\":" + JsonUtf8String(proxy);
    opts += "}";

    std::string addParams = "[[" + JsonUtf8String(url) + "]," + opts + "]";
    std::string body;
    if (!Call("aria2.addUri", addParams, body, err)) return false;
    std::wstring gid;
    if (!FindJsonString(body, "result", gid) || gid.empty()) { err = L"aria2 未返回 GID"; return false; }

    ULONGLONG started = GetTickCount64();
    int lastPct = -1;
    int64_t lastBytes = -1;
    while (true) {
        if (canceled && canceled()) {
            ForceRemove(gid);
            err = L"已取消";
            return false;
        }
        std::wstring status;
        int completed = 0;
        int64_t total = -1;
        std::wstring se;
        if (!TellStatus(gid, status, completed, total, se)) {
            ForceRemove(gid);
            err = se.empty() ? L"aria2 状态查询失败" : se;
            return false;
        }
        // completedLength 是实际已下载字节数，不受 aria2 file-allocation=falloc 预分配影响。
        if (bytes) {
            if (lastBytes < 0) lastBytes = 0;
            if (completed >= lastBytes) {
                if (completed > lastBytes) bytes((int64_t)(completed - lastBytes));
            } else {
                // 断线重连或服务端重定向时 completedLength 可能回退，重置基线后继续统计。
                if (completed > 0) bytes(completed);
            }
            lastBytes = completed;
        }
        if (status == L"complete") break;
        if (status == L"error" || status == L"removed") {            std::wstring msg;
            std::string b2;
            std::wstring ce;
            if (Call("aria2.tellStatus", "[" + JsonUtf8String(gid) + ", [\"errorCode\",\"errorMessage\"]]", b2, ce)) {
                FindJsonString(b2, "errorMessage", msg);
            }
            err = msg.empty() ? (L"aria2 下载失败（" + status + L"）") : (L"aria2：" + msg);
            ForceRemove(gid);
            return false;
        }
        if (total > 0 && progress) {
            // 与调用方约定统一用万分之一为基准（0-10000），便于分片列表显示两位小数。
            int pct = (int)(completed * 10000LL / total);
            if (pct != lastPct) { lastPct = pct; progress(pct); }
        }
        if (GetTickCount64() - started > 15ULL * 60ULL * 1000ULL) {
            ForceRemove(gid);
            err = L"aria2 下载超时";
            return false;
        }
        Sleep(30);
    }
    // 去掉 aria2 的 .aria2 控制文件；某些异常退出会留下它。
    DeleteFileW((fullPath + L".aria2").c_str());
    if (!FileExists(fullPath)) { err = L"aria2 完成后文件不存在"; return false; }
    if (progress) progress(10000);
    return true;
}

void Aria2Client::Stop() {
    if (!process_) {
        available_ = false;
        return;
    }
    if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT && available_.load()) {
        std::string body;
        std::wstring err;
        Call("aria2.shutdown", "[]", body, err);
        WaitForSingleObject(process_, 500);
    }
    if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) {
        TerminateProcess(process_, 0);
        WaitForSingleObject(process_, 300);
    }
    CloseHandle(process_);
    process_ = nullptr;
    processId_ = 0;
    available_ = false;
    port_ = 0;
    rpcUrl_.clear();
}

void Aria2Client::StopFast() {
    if (process_) {
        TerminateProcess(process_, 0);
        WaitForSingleObject(process_, 200);
        CloseHandle(process_);
        process_ = nullptr;
    }
    processId_ = 0;
    available_ = false;
    port_ = 0;
    rpcUrl_.clear();
}
