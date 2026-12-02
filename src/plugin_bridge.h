#pragma once
#include "common.h"

struct PluginItem {
    std::wstring file;
    std::wstring name;
    std::wstring desc;
    std::vector<std::wstring> keywords;
    std::vector<std::wstring> auth;
    bool started = true;
    bool api2 = false;
    int takeovers = 0;   // 解析地址接管次数
    int rewrites = 0;    // 分片/KEY 改写次数
    int decrypts = 0;    // 插件解密次数
};

struct PluginMenuEntry {
    int plugin = 0;
    int id = 0;
    std::wstring text;
};

struct PluginEvent {
    int type = 0;  // 0=log, 1=add-task
    int level = 0;
    std::wstring text;
    std::wstring url;
    std::wstring name;
    std::wstring headers;
};

// 32 位插件宿主（plugin_host.exe）的客户端。
// 易语言 .dxy 插件是 32 位 DLL，主程序是 64 位，只能跨进程调用。
class PluginBridge {
public:
    static PluginBridge& Inst();

    bool Start();
    void Stop();
    bool Running() const { return running_; }
    bool HostFound() const { return hostFound_; }

    std::vector<PluginItem> Items() const;
    int Count() const;

    // 关键词命中时调用插件的“解析地址”，返回改写后的地址；未接管返回空。
    std::wstring RewritePlaylist(const std::wstring& url, const std::vector<std::wstring>& headers, int* pluginIndex);
    std::wstring RewriteTs(const std::wstring& url, const std::wstring& domain, const std::vector<std::wstring>& headers, int pluginIndex);
    std::wstring RewriteKey(const std::wstring& url, const std::vector<std::wstring>& headers, const std::wstring& domain, int pluginIndex);
    bool DecryptFile(const std::wstring& path, const std::wstring& ivHex, const std::wstring& keyHex, int pluginIndex);
    bool CallMenu(int pluginIndex);
    std::vector<PluginMenuEntry> Menus();
    bool InvokeMenu(int pluginIndex, int itemId);
    bool PollEvents(std::vector<PluginEvent>& events);

    bool HasEvent(int pluginIndex, const wchar_t* event) const;
    std::wstring LastError() const;

private:
    PluginBridge() {}
    bool Request(const std::string& cmd, std::string& resp);
    bool ReadLine(std::string& line, DWORD timeoutMs);
    bool WriteAll(const std::string& data);
    void ParseMeta(const std::string& line);
    bool EventLocked(int idx, const wchar_t* event) const;

    HANDLE read_ = nullptr;
    HANDLE write_ = nullptr;
    HANDLE proc_ = nullptr;
    std::string buf_;
    mutable Mutex mu_;
    bool running_ = false;
    bool hostFound_ = false;
    std::wstring lastError_;
    std::vector<PluginItem> items_;
};
