#pragma once
#include "common.h"

// 原版下载内核是随程序分发的 aria2c.exe + JSON-RPC。
// 这里优先走同目录 aria2c；启动失败、任务失败或用户勾选“强制使用内置下载”时，
// DownloadTask 会回退到内置 WinHTTP 分片下载。
class Aria2Client {
public:
    static Aria2Client& Inst();

    bool Start(const std::wstring& exeDir);
    void Stop();
    void StopFast();
    bool Available() const { return available_.load(); }
    int Port() const { return port_; }
    // aria2 的 max-concurrent-downloads 是全局队列上限；分片并发设置变化时同步调整，
    // 避免分片线程数被旧的 8 路上限截断。
    void SetMaxConcurrentDownloads(int n);

    bool Download(const std::wstring& url,
                  const std::wstring& fullPath,
                  const std::vector<std::wstring>& headers,
                  const std::wstring& proxy,
                  std::function<void(int)> progress,   // 0-10000，万分之一为基准
                  std::function<void(int64_t)> bytes,
                  std::function<bool()> canceled,
                  std::wstring& err);

    bool ForceRemove(const std::wstring& gid);

private:
    Aria2Client() = default;
    bool StartOnPort(int port, std::wstring& err);
    bool Call(const std::string& method, const std::string& params, std::string& body, std::wstring& err);
    bool TellStatus(const std::wstring& gid, std::wstring& status, int& completed, int64_t& total, std::wstring& err);

    std::wstring exeDir_;
    std::wstring rpcUrl_;
    HANDLE process_ = nullptr;
    DWORD processId_ = 0;
    int port_ = 0;
    std::atomic<bool> available_{ false };
    std::atomic<int> maxConcurrent_{ 8 };
    Mutex mu_;
};
