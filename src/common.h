#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdint.h>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <atomic>
#include <functional>
#include <algorithm>
#include <map>
#include <set>

// MinGW 8.1 (win32 threads) does not provide std::mutex/std::thread.
// Small Win32 wrappers keep the build on the user's existing GCC 8.1 toolchain.
class Mutex {
public:
    Mutex() { InitializeCriticalSection(&cs_); }
    ~Mutex() { DeleteCriticalSection(&cs_); }
    void lock() { EnterCriticalSection(&cs_); }
    void unlock() { LeaveCriticalSection(&cs_); }
private:
    CRITICAL_SECTION cs_;
};
class Guard {
public:
    explicit Guard(Mutex& m) : m_(m) { m_.lock(); }
    ~Guard() { m_.unlock(); }
private:
    Mutex& m_;
};
class Thread {
public:
    Thread() {}
    ~Thread() { if (h_) { WaitForSingleObject(h_, INFINITE); CloseHandle(h_); h_ = nullptr; } }
    Thread(const Thread&) = delete;
    Thread& operator=(const Thread&) = delete;
    Thread(Thread&& o) noexcept : h_(o.h_) { o.h_ = nullptr; }
    Thread& operator=(Thread&& o) noexcept {
        if (this != &o) { Join(); h_ = o.h_; o.h_ = nullptr; }
        return *this;
    }
    template<class F>
    bool Start(F fn) {
        if (h_) return false;
        auto* p = new std::function<void()>(std::move(fn));
        h_ = CreateThread(nullptr, 0, &Thread::Proc, p, 0, nullptr);
        if (!h_) { delete p; return false; }
        return true;
    }
    bool Joinable() const { return h_ != nullptr; }
    void Join() {
        if (!h_) return;
        WaitForSingleObject(h_, INFINITE);
        CloseHandle(h_);
        h_ = nullptr;
    }
    // 有界等待：返回 true 表示线程已结束并已回收句柄。
    // 退出/清空队列时用它避免网络线程卡住界面，超时后由调用方决定是否强制退出进程。
    bool JoinFor(DWORD ms) {
        if (!h_) return true;
        if (WaitForSingleObject(h_, ms) != WAIT_OBJECT_0) return false;
        CloseHandle(h_);
        h_ = nullptr;
        return true;
    }
private:
    static DWORD WINAPI Proc(LPVOID p) {
        auto* fn = (std::function<void()>*)p;
        (*fn)();
        delete fn;
        return 0;
    }
    HANDLE h_ = nullptr;
};


// ---------- string / path ----------
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring GbkToWide(const std::string& s);
std::string WideToGbk(const std::wstring& s);
std::wstring TrimW(const std::wstring& s);
std::wstring ToLowerW(std::wstring s);
std::vector<std::wstring> SplitW(const std::wstring& s, wchar_t sep);
std::wstring JoinPath(const std::wstring& a, const std::wstring& b);
std::wstring GetExeDir();
std::wstring GetExePath();
bool FileExists(const std::wstring& path);
bool DirExists(const std::wstring& path);
bool EnsureDir(const std::wstring& path);
bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out);
bool WriteFileBytes(const std::wstring& path, const std::vector<uint8_t>& data);
std::string ReadFileTextUtf8(const std::wstring& path);
bool WriteFileTextUtf8(const std::wstring& path, const std::string& text);
bool DeleteDirRecursive(const std::wstring& path);
std::wstring SanitizeFileName(const std::wstring& name);
std::wstring NowStamp();
std::wstring NowHHMM();
std::wstring UniquePath(const std::wstring& path);
std::wstring FormatBytes(int64_t bytes);

// ---------- encoding ----------
std::string Base64Decode(const std::string& in);
std::string Base64Encode(const std::string& in);
std::string UrlDecode(const std::string& in);
std::string UrlEncode(const std::string& in);
std::wstring JsonEscapeW(const std::wstring& s);

// ---------- url ----------
struct ParsedUrl {
    std::wstring scheme;
    std::wstring host;
    int port = 0;
    std::wstring pathQuery;
    bool secure = false;
};
bool ParseUrl(const std::wstring& url, ParsedUrl& out);
std::wstring ResolveUrl(const std::wstring& base, const std::wstring& rel);

// ---------- log ----------
class Logger {
public:
    static Logger& Inst();
    void Init(const std::wstring& dir);
    void Line(const std::wstring& text);
    void Error(const std::wstring& text);
    std::vector<std::wstring> Drain();
    void FlushToDisk();
    void SetFileEnabled(bool enabled);
    bool FileEnabled();
private:
    Mutex mu_;
    Mutex fileMu_;
    std::vector<std::wstring> pending_;
    std::vector<std::wstring> diskPending_;
    std::wstring dir_;
    bool fileEnabled_ = true;
};

// ---------- utf8/wide helpers for Win32 ----------
std::wstring GetWindowTextStr(HWND h);
void SetWindowTextStr(HWND h, const std::wstring& s);
std::wstring GetDlgItemTextStr(HWND h, int id);

// ---------- DPI helpers ----------
// 动态调用 GetDpiForWindow（Win10+），旧系统回退到屏幕 DPI。
UINT GetDpiForWindowCompat(HWND hwnd);
UINT GetSystemDpiCompat();
// 界面缩放 DPI：125% 及以下保持 v0.0.36 的 96 DPI 初始尺寸，150% 以上按实际 DPI 放大。
UINT GetLayoutDpiForDpi(UINT actualDpi);
UINT GetLayoutDpiForWindowCompat(HWND hwnd);
int ScaleForDpi(int value, UINT dpi);
HFONT CreateDpiFont(int pointSize, UINT dpi, int weight = FW_NORMAL);

// ---------- json tiny helpers ----------
std::wstring JsonString(const std::wstring& utf8OrWide);
std::string JsonUtf8String(const std::wstring& s);
