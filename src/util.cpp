#include "common.h"
#include <cwctype>
#include <sstream>
#include <iomanip>

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}
std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}
std::wstring GbkToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(936, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(936, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}
std::string WideToGbk(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(936, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(936, 0, s.c_str(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}
std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) a++;
    while (b > a && iswspace(s[b - 1])) b--;
    return s.substr(a, b - a);
}
std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = towlower(c);
    return s;
}
std::vector<std::wstring> SplitW(const std::wstring& s, wchar_t sep) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t c : s) {
        if (c == sep) { out.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}
std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::wstring r = a;
    if (r.back() != L'\\' && r.back() != L'/') r += L'\\';
    size_t i = 0;
    while (i < b.size() && (b[i] == L'\\' || b[i] == L'/')) i++;
    r += b.substr(i);
    return r;
}
std::wstring GetExePath() {
    wchar_t buf[MAX_PATH * 4];
    GetModuleFileNameW(nullptr, buf, _countof(buf));
    return buf;
}
std::wstring GetExeDir() {
    std::wstring p = GetExePath();
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : p.substr(0, pos);
}
bool FileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool DirExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
bool EnsureDir(const std::wstring& path) {
    if (path.empty()) return false;
    if (DirExists(path)) return true;
    std::wstring parent = path;
    size_t pos = parent.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos > 1) {
        std::wstring p = parent.substr(0, pos);
        if (!p.empty() && p.back() == L':') p += L'\\';
        if (!EnsureDir(p)) return false;
    }
    if (CreateDirectoryW(path.c_str(), nullptr) == FALSE) {
        return GetLastError() == ERROR_ALREADY_EXISTS;
    }
    return true;
}
bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(h, &sz) && sz.QuadPart >= 0 && sz.QuadPart < (1LL << 31)) {
        out.resize((size_t)sz.QuadPart);
        size_t done = 0;
        while (done < out.size()) {
            DWORD rd = 0;
            if (!ReadFile(h, out.data() + done, (DWORD)(out.size() - done), &rd, nullptr) || rd == 0) break;
            done += rd;
        }
        out.resize(done);
        CloseHandle(h);
        return done == (size_t)sz.QuadPart;
    }
    CloseHandle(h);
    return false;
}
bool WriteFileBytes(const std::wstring& path, const std::vector<uint8_t>& data) {
    std::wstring dir = path;
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos) EnsureDir(dir.substr(0, pos));
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t done = 0;
    bool ok = true;
    while (done < data.size()) {
        DWORD wr = 0;
        if (!WriteFile(h, data.data() + done, (DWORD)(data.size() - done), &wr, nullptr) || wr == 0) { ok = false; break; }
        done += wr;
    }
    CloseHandle(h);
    return ok;
}
std::string ReadFileTextUtf8(const std::wstring& path) {
    std::vector<uint8_t> b;
    if (!ReadFileBytes(path, b)) return "";
    std::string s((const char*)b.data(), b.size());
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    return s;
}
bool WriteFileTextUtf8(const std::wstring& path, const std::string& text) {
    std::vector<uint8_t> b(text.begin(), text.end());
    return WriteFileBytes(path, b);
}
bool DeleteDirRecursive(const std::wstring& path) {
    if (!DirExists(path)) return true;
    WIN32_FIND_DATAW fd{};
    std::wstring pattern = JoinPath(path, L"*");
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = JoinPath(path, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteDirRecursive(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(path.c_str()) != FALSE;
}
std::wstring SanitizeFileName(const std::wstring& name) {
    std::wstring out;
    for (wchar_t c : name) {
        if (c < 32 || wcschr(L"\\/:*?\"<>|,", c)) out.push_back(L'_');
        else out.push_back(c);
    }
    std::wstring t = TrimW(out);
    while (!t.empty() && (t.back() == L'.' || t.back() == L' ')) t.pop_back();
    if (t.empty()) t = L"m3u8_task";
    if (t.size() > 120) t = t.substr(0, 120);
    return t;
}
std::wstring NowStamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64];
    swprintf_s(buf, L"%04d%02d%02d_%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}
std::wstring NowHHMM() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[16];
    swprintf_s(buf, L"%02d:%02d", st.wHour, st.wMinute);
    return buf;
}
std::wstring UniquePath(const std::wstring& path) {
    if (!FileExists(path) && !DirExists(path)) return path;
    std::wstring dir = path, base, ext;
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) { dir = path.substr(0, slash); base = path.substr(slash + 1); }
    else base = path;
    size_t dot = base.find_last_of(L'.');
    std::wstring stem = dot == std::wstring::npos ? base : base.substr(0, dot);
    if (dot != std::wstring::npos) ext = base.substr(dot);
    for (int i = 1; i < 10000; ++i) {
        wchar_t buf[32]; swprintf_s(buf, L" (%d)", i);
        std::wstring p = dir.empty() ? (stem + buf + ext) : JoinPath(dir, stem + buf + ext);
        if (!FileExists(p) && !DirExists(p)) return p;
    }
    return path;
}
std::wstring FormatBytes(int64_t bytes) {
    wchar_t buf[64];
    if (bytes >= 1024LL * 1024 * 1024) swprintf_s(buf, L"%.2f GB", bytes / 1073741824.0);
    else if (bytes >= 1024LL * 1024) swprintf_s(buf, L"%.1f MB", bytes / 1048576.0);
    else if (bytes >= 1024) swprintf_s(buf, L"%.1f KB", bytes / 1024.0);
    else swprintf_s(buf, L"%lld B", (long long)bytes);
    return buf;
}

std::string Base64Decode(const std::string& in) {
    static const std::string b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, bits = 0;
    for (char ch : in) {
        if (ch == '=' || ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t') continue;
        int idx = (int)b64.find(ch);
        if (idx < 0) {
            if (ch == '-') idx = 62;
            else if (ch == '_') idx = 63;
            else continue;
        }
        val = (val << 6) | idx;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((char)((val >> bits) & 0xFF));
        }
    }
    return out;
}
std::string Base64Encode(const std::string& in) {
    static const std::string b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, bits = 0;
    for (unsigned char c : in) {
        val = (val << 8) | c;
        bits += 8;
        while (bits >= 6) { bits -= 6; out.push_back(b64[(val >> bits) & 0x3F]); }
    }
    if (bits > 0) out.push_back(b64[(val << (6 - bits)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}
std::string UrlDecode(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '+') out.push_back(' ');
        else if (c == '%' && i + 2 < in.size()) {
            auto hex = [](char x)->int {
                if (x >= '0' && x <= '9') return x - '0';
                if (x >= 'a' && x <= 'f') return x - 'a' + 10;
                if (x >= 'A' && x <= 'F') return x - 'A' + 10;
                return -1;
            };
            int a = hex(in[i + 1]), b = hex(in[i + 2]);
            if (a >= 0 && b >= 0) { out.push_back((char)((a << 4) | b)); i += 2; }
            else out.push_back(c);
        } else out.push_back(c);
    }
    return out;
}
std::string UrlEncode(const std::string& in) {
    std::string out;
    for (unsigned char c : in) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out.push_back((char)c);
        else {
            char buf[4]; sprintf_s(buf, "%%%02X", c); out += buf;
        }
    }
    return out;
}
std::wstring JsonEscapeW(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        switch (c) {
        case L'\\': out += L"\\\\"; break;
        case L'"': out += L"\\\""; break;
        case L'\n': out += L"\\n"; break;
        case L'\r': out += L"\\r"; break;
        case L'\t': out += L"\\t"; break;
        default: out.push_back(c);
        }
    }
    return out;
}
std::string JsonUtf8String(const std::wstring& s) {
    return "\"" + WideToUtf8(JsonEscapeW(s)) + "\"";
}
std::wstring JsonString(const std::wstring& s) { return L"\"" + JsonEscapeW(s) + L"\""; }

bool ParseUrl(const std::wstring& url, ParsedUrl& out) {
    out = ParsedUrl{};
    std::wstring u = TrimW(url);
    size_t p = u.find(L"://");
    if (p == std::wstring::npos) return false;
    out.scheme = ToLowerW(u.substr(0, p));
    if (out.scheme == L"file") return false;
    out.secure = out.scheme == L"https";
    if (out.scheme != L"http" && out.scheme != L"https") return false;
    std::wstring rest = u.substr(p + 3);
    size_t slash = rest.find_first_of(L"/?#");
    std::wstring authority = slash == std::wstring::npos ? rest : rest.substr(0, slash);
    std::wstring pathq = slash == std::wstring::npos ? L"/" : rest.substr(slash);
    out.port = out.secure ? 443 : 80;
    if (!authority.empty() && authority[0] == L'[') {
        size_t close = authority.find(L']');
        if (close == std::wstring::npos) return false;
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == L':')
            out.port = _wtoi(authority.substr(close + 2).c_str());
    } else {
        size_t colon = authority.rfind(L':');
        if (colon != std::wstring::npos && authority.find(L':') == colon) {
            out.host = authority.substr(0, colon);
            out.port = _wtoi(authority.substr(colon + 1).c_str());
        } else out.host = authority;
    }
    size_t frag = pathq.find(L'#');
    if (frag != std::wstring::npos) pathq = pathq.substr(0, frag);
    if (pathq.empty()) pathq = L"/";
    out.pathQuery = pathq;
    return !out.host.empty() && out.port > 0 && out.port < 65536;
}
static std::wstring NormalizePath(const std::wstring& path) {
    std::vector<std::wstring> parts;
    std::wstring cur;
    for (wchar_t c : path) {
        if (c == L'/') { if (!cur.empty()) { parts.push_back(cur); cur.clear(); } }
        else cur.push_back(c);
    }
    if (!cur.empty()) parts.push_back(cur);
    std::vector<std::wstring> out;
    for (auto& p : parts) {
        if (p == L".") continue;
        if (p == L"..") { if (!out.empty()) out.pop_back(); }
        else out.push_back(p);
    }
    std::wstring r;
    for (auto& p : out) { r += L"/"; r += p; }
    if (r.empty()) r = L"/";
    if (path.size() && path[0] == L'/' && r.size() && r[0] != L'/') r = L"/" + r;
    return r;
}
std::wstring ResolveUrl(const std::wstring& base, const std::wstring& rel) {
    std::wstring r = TrimW(rel);
    if (r.empty()) return base;
    if (r.find(L"://") != std::wstring::npos) return r;
    ParsedUrl b;
    if (!ParseUrl(base, b)) {
        // local file base
        std::wstring dir = base;
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) dir = dir.substr(0, slash);
        if (!r.empty() && r[0] == L'/') r.erase(0, 1);
        return JoinPath(dir, r);
    }
    if (r.size() >= 2 && r[0] == L'/' && r[1] == L'/') return b.scheme + L":" + r;
    std::wstring origin = b.scheme + L"://" + (b.host.find(L':') != std::wstring::npos ? L"[" + b.host + L"]" : b.host);
    if ((b.secure && b.port != 443) || (!b.secure && b.port != 80)) {
        wchar_t pbuf[16]; swprintf_s(pbuf, L":%d", b.port); origin += pbuf;
    }
    if (!r.empty() && r[0] == L'/') return origin + NormalizePath(r);
    if (!r.empty() && r[0] == L'?') {
        std::wstring path = b.pathQuery;
        size_t q = path.find(L'?'); if (q != std::wstring::npos) path = path.substr(0, q);
        return origin + path + r;
    }
    std::wstring path = b.pathQuery;
    size_t q = path.find(L'?'); if (q != std::wstring::npos) path = path.substr(0, q);
    size_t slash = path.find_last_of(L'/');
    std::wstring dir = slash == std::wstring::npos ? L"/" : path.substr(0, slash + 1);
    return origin + NormalizePath(dir + r);
}

Logger& Logger::Inst() { static Logger l; return l; }
void Logger::Init(const std::wstring& dir) {
    Guard lk(mu_);
    dir_ = dir;
    EnsureDir(dir_);
    // 每次启动先清空上一次的 log.log，再写本次启动日志。
    WriteFileTextUtf8(JoinPath(dir_, L"log.log"), "");
    pending_.clear();
    diskPending_.clear();
}
void Logger::Line(const std::wstring& text) {
    std::wstring line = L"[" + NowHHMM() + L"]" + text;
    {
        Guard lk(mu_);
        pending_.push_back(line);
        diskPending_.push_back(line);
    }
    FlushToDisk();
}
void Logger::Error(const std::wstring& text) {
    Line(L"[错误]" + text);
    Guard lk(mu_);
    if (!dir_.empty()) {
        std::wstring p = JoinPath(dir_, L"错误日志.txt");
        std::string old = ReadFileTextUtf8(p);
        old += WideToUtf8(L"[" + NowStamp() + L"]" + text + L"\r\n");
        WriteFileTextUtf8(p, old);
    }
}
std::vector<std::wstring> Logger::Drain() {
    Guard lk(mu_);
    std::vector<std::wstring> out;
    out.swap(pending_);
    return out;
}
void Logger::FlushToDisk() {
    std::vector<std::wstring> lines;
    {
        Guard lk(mu_);
        if (dir_.empty()) return;
        if (!fileEnabled_) {
            diskPending_.clear();
            return;
        }
        lines.swap(diskPending_);
    }
    std::wstring p = JoinPath(dir_, L"log.log");
    Guard fileLock(fileMu_);
    std::string old = ReadFileTextUtf8(p);
    for (auto& l : lines) old += WideToUtf8(l + L"\r\n");
    WriteFileTextUtf8(p, old);
}
void Logger::SetFileEnabled(bool enabled) {
    Guard lk(mu_);
    fileEnabled_ = enabled;
    if (!enabled) diskPending_.clear();
}
bool Logger::FileEnabled() {
    Guard lk(mu_);
    return fileEnabled_;
}

std::wstring GetWindowTextStr(HWND h) {
    wchar_t buf[4096];
    GetWindowTextW(h, buf, _countof(buf));
    return buf;
}
void SetWindowTextStr(HWND h, const std::wstring& s) { SetWindowTextW(h, s.c_str()); }
std::wstring GetDlgItemTextStr(HWND h, int id) {
    return GetWindowTextStr(GetDlgItem(h, id));
}

UINT GetDpiForWindowCompat(HWND hwnd) {
    typedef UINT(WINAPI* GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn fn = (GetDpiForWindowFn)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (fn) {
        UINT dpi = fn(hwnd);
        if (dpi) return dpi;
    }
    HDC dc = GetDC(hwnd);
    UINT dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc) ReleaseDC(hwnd, dc);
    return dpi ? dpi : 96;
}

UINT GetSystemDpiCompat() {
    return GetDpiForWindowCompat(nullptr);
}

UINT GetLayoutDpiForDpi(UINT actualDpi) {
    // 125%（120 DPI）及以下保持 v0.0.36 的 96 DPI 初始界面；
    // 150% 及以上才按实际 DPI 放大，避免 125% 下窗口和字体整体变大。
    if (actualDpi <= 120) return 96;
    return actualDpi;
}

UINT GetLayoutDpiForWindowCompat(HWND hwnd) {
    return GetLayoutDpiForDpi(GetDpiForWindowCompat(hwnd));
}

int ScaleForDpi(int value, UINT dpi) {
    if (!dpi) dpi = 96;
    return MulDiv(value, (int)dpi, 96);
}

HFONT CreateDpiFont(int pointSize, UINT dpi, int weight) {
    if (!dpi) dpi = 96;
    return CreateFontW(-MulDiv(pointSize, (int)dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}
