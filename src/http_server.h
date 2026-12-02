#pragma once
#include "common.h"

struct HttpTask {
    std::wstring name;
    std::wstring url;
    std::wstring outputDir;
    std::wstring customKey;
    std::vector<std::wstring> headers;
    bool ignoreFail = false;
};

class HttpServer {
public:
    HttpServer();
    ~HttpServer();
    bool Start(HWND notifyWnd, int& port, std::wstring& err);
    void Stop();
    int Port() const { return port_; }
    void SetInfoProvider(std::function<std::string()> fn) { infoProvider_ = std::move(fn); }
    void SetTaskHandler(std::function<void(HttpTask*)> fn) { taskHandler_ = std::move(fn); }
    void SetConfigHandler(std::function<void(bool ignoreFail)> fn) { configHandler_ = std::move(fn); }
    void SetLogHandler(std::function<void(bool enabled)> fn) { logHandler_ = std::move(fn); }

private:
    void AcceptLoop();
    void HandleClient(SOCKET s);
    std::string BuildInfo();
    bool ProcessData(const std::string& data, int type, std::wstring& err);
    HWND notify_ = nullptr;
    SOCKET listen_ = INVALID_SOCKET;
    Thread thread_;
    std::atomic<bool> stop_{ false };
    int port_ = 0;
    std::function<std::string()> infoProvider_;
    std::function<void(HttpTask*)> taskHandler_;
    std::function<void(bool)> configHandler_;
    std::function<void(bool)> logHandler_;
    Mutex cfgMu_;
    bool defaultIgnoreFail_ = false;
    std::wstring defaultOutput_;
    std::wstring defaultKey_;
    std::vector<std::wstring> defaultHeaders_;
};
