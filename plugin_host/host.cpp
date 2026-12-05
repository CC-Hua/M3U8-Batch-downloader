// M3U8_Rewrite 插件宿主（32 位）
// 易语言编译出的 .dxy 插件是 32 位 DLL，而主程序是 64 位，
// 因此由本进程负责加载插件、解析“插件信息”协议，并通过标准输入输出与主程序通信。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wctype.h>
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <algorithm>
#include "../plugin_sdk/m3u8_plugin_api.h"

// ---------------- 基础工具 ----------------
static std::string B64Encode(const std::string& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, valb = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) { out.push_back(tbl[(val >> valb) & 0x3F]); valb -= 6; }
    }
    if (valb > -6) out.push_back(tbl[((val << 8) >> (valb + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}
static std::string B64Decode(const std::string& in) {
    static int rev[256];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 256; ++i) rev[i] = -1;
        const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) rev[(unsigned char)tbl[i]] = i;
        init = true;
    }
    std::string out;
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (c == '=' || rev[c] < 0) continue;
        val = (val << 6) + rev[c];
        valb += 6;
        if (valb >= 0) { out.push_back((char)((val >> valb) & 0xFF)); valb -= 8; }
    }
    return out;
}
static std::wstring GbkToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(936, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(936, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static std::string WideToGbk(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(936, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string a(n, '\0');
    WideCharToMultiByte(936, 0, s.c_str(), (int)s.size(), &a[0], n, nullptr, nullptr);
    return a;
}
static std::string Utf8ToGbk(const std::string& s) {
    if (s.empty()) return "";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return WideToGbk(w);
}
static std::string GbkToUtf8(const std::string& s) {
    std::wstring w = GbkToWide(s);
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &u[0], n, nullptr, nullptr);
    return u;
}
static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &u[0], n, nullptr, nullptr);
    return u;
}

// ---------------- 微 JSON 解析 ----------------
// 只处理“插件信息”这种对象：值是字符串或字符串数组。
struct MiniJson {
    std::map<std::string, std::vector<std::string>> kv;
    bool Parse(const std::string& s) {
        size_t i = 0;
        Skip(s, i);
        if (i >= s.size() || s[i] != '{') return false;
        ++i;
        while (i < s.size()) {
            Skip(s, i);
            if (i < s.size() && s[i] == '}') return true;
            std::string key;
            if (!Str(s, i, key)) return false;
            Skip(s, i);
            if (i >= s.size() || s[i] != ':') return false;
            ++i;
            Skip(s, i);
            if (i < s.size() && s[i] == '[') {
                ++i;
                std::vector<std::string> arr;
                while (i < s.size()) {
                    Skip(s, i);
                    if (i < s.size() && s[i] == ']') { ++i; break; }
                    std::string v;
                    if (!Str(s, i, v)) return false;
                    arr.push_back(v);
                    Skip(s, i);
                    if (i < s.size() && s[i] == ',') ++i;
                }
                kv[key] = arr;
            } else {
                std::string v;
                if (!Str(s, i, v)) return false;
                kv[key] = std::vector<std::string>{ v };
            }
            Skip(s, i);
            if (i < s.size() && s[i] == ',') ++i;
        }
        return true;
    }
    std::string Get(const std::string& k) const {
        auto it = kv.find(k);
        return it == kv.end() || it->second.empty() ? "" : it->second[0];
    }
    std::vector<std::string> Arr(const std::string& k) const {
        auto it = kv.find(k);
        return it == kv.end() ? std::vector<std::string>{} : it->second;
    }
private:
    static void Skip(const std::string& s, size_t& i) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }
    static bool Str(const std::string& s, size_t& i, std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c == '\\' && i < s.size()) {
                char e = s[i++];
                switch (e) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (i + 4 <= s.size()) {
                        unsigned cp = (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                        i += 4;
                        if (cp < 0x80) out.push_back((char)cp);
                        else {
                            // UTF-16 -> GBK
                            wchar_t wbuf[2] = { (wchar_t)cp, 0 };
                            char mb[8] = { 0 };
                            int n = WideCharToMultiByte(936, 0, wbuf, 1, mb, sizeof(mb), nullptr, nullptr);
                            out.append(mb, n);
                        }
                    }
                    break;
                }
                default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        if (i < s.size() && s[i] == '"') { ++i; return true; }
        return false;
    }
};

// ---------------- 易语言插件 ABI ----------------
// 注意：MSVC 下 __try 不能与需要析构的 C++ 对象混用（C2712），
// 因此所有带 SEH 的调用都收敛到只含 POD 的薄函数里。
typedef int(__stdcall* FnBool)();
typedef int(__stdcall* FnVoid)();
typedef int(__stdcall* FnInt1)(int);
typedef int(__stdcall* FnStr2)(const char*, const char*);
typedef int(__stdcall* FnStr3)(const char*, const char*, const char*);

static int SehCall0(int fn) {
    if (!fn) return 0;
    __try { return ((FnBool)(intptr_t)fn)(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int SehCallVoid(int fn) {
    if (!fn) return 0;
    __try { ((FnVoid)(intptr_t)fn)(); return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int SehCallInt1(int fn, int v) {
    if (!fn) return 0;
    __try { return ((FnInt1)(intptr_t)fn)(v); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int SehReadStr(int p, char* out, int cap) {
    if (!p || !out || cap <= 0) return -1;
    __try {
        const char* s = (const char*)(intptr_t)p;
        int i = 0;
        while (i < cap - 1 && s[i]) { out[i] = s[i]; ++i; }
        out[i] = 0;
        return i;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
        return -1;
    }
}
static int SehCall2(int fn, const char* a, const char* b, char* out, int cap) {
    int p = 0;
    __try { p = ((FnStr2)(intptr_t)fn)(a, b); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return SehReadStr(p, out, cap);
}
static int SehCall3(int fn, const char* a, const char* b, const char* c, char* out, int cap) {
    int p = 0;
    __try { p = ((FnStr3)(intptr_t)fn)(a, b, c); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return SehReadStr(p, out, cap);
}
static int SehCallDec(int fn, const char* path, const char* iv, const char* key) {
    if (!fn) return 0;
    __try { return ((FnStr3)(intptr_t)fn)(path, iv, key); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

struct PluginMenu {
    int id = 0;
    std::string text;  // UTF-8
};

struct PluginEvent {
    int type = 0;  // 0=log, 1=add-task
    int level = 0;
    std::string text;     // log
    std::string url;      // add-task
    std::string name;     // add-task
    std::string headers;  // add-task
};

struct Plugin {
    std::wstring file;
    std::wstring name;        // 文件名（不含扩展名）
    std::string descGbk;      // 插件说明（GBK）
    std::vector<std::string> keywords;  // 接管关键词（GBK）
    std::vector<std::string> auth;
    HMODULE mod = nullptr;
    FnBool start = nullptr;
    FnBool close = nullptr;
    FnStr2 m3u8 = nullptr;
    FnStr3 ts = nullptr;
    FnStr3 decrypt = nullptr;
    FnStr3 key = nullptr;
    FnVoid menu = nullptr;
    FnInt1 option = nullptr;
    FnInt1 menuAction = nullptr;
    bool api2 = false;
    bool started = false;
    std::vector<PluginMenu> menus;
};

static std::vector<Plugin> g_plugins;
static std::deque<PluginEvent> g_events;
static Plugin* g_menuOwner = nullptr;
static int g_nextMenuId = 1;
static const char* g_hostVersion = "0.0.39";

// 插件可能传 GBK（易语言/VC 默认代码页），也可能传 UTF-8。
// 合法 UTF-8 原样保留，否则按 GBK 转成 UTF-8，避免菜单/日志乱码。
static bool IsValidUtf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { ++i; continue; }
        int n = 0;
        if ((c & 0xE0) == 0xC0) n = 1;
        else if ((c & 0xF0) == 0xE0) n = 2;
        else if ((c & 0xF8) == 0xF0) n = 3;
        else return false;
        if (i + n >= s.size()) return false;
        for (int k = 1; k <= n; ++k) {
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        }
        i += n + 1;
    }
    return true;
}
static std::string ApiText(const char* p) {
    if (!p) return "";
    std::string s(p);
    if (s.empty() || IsValidUtf8(s)) return s;
    return GbkToUtf8(s);
}

static int __stdcall ApiLog(int level, const char* msg) {
    PluginEvent e;
    e.type = 0;
    e.level = level;
    e.text = ApiText(msg);
    g_events.push_back(e);
    return 1;
}

static int __stdcall ApiAddTask(const char* url, const char* name, const char* headers) {
    if (!url || !*url) return 0;
    PluginEvent e;
    e.type = 1;
    e.url = ApiText(url);
    e.name = ApiText(name);
    e.headers = ApiText(headers);
    g_events.push_back(e);
    return 1;
}

static const char* __stdcall ApiGetVersion() {
    return g_hostVersion;
}

static const char* __stdcall ApiGetProxy() {
    return "";
}

static int __stdcall ApiAddMenu(const char* text, int id) {
    if (!g_menuOwner) return 0;
    if (id <= 0) id = g_nextMenuId++;
    PluginMenu m;
    m.id = id;
    m.text = ApiText(text);
    g_menuOwner->menus.push_back(m);
    return id;
}

static M3U8HostApi g_hostApi = {
    sizeof(M3U8HostApi),
    M3U8_PLUGIN_API_VERSION,
    ApiLog,
    ApiAddTask,
    ApiGetVersion,
    ApiGetProxy,
    ApiAddMenu
};

static void Emit(const std::string& line) {
    fwrite(line.data(), 1, line.size(), stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

static std::wstring BaseNameNoExt(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos ? name : name.substr(0, dot);
}

static bool LoadOne(const std::wstring& path) {
    HMODULE mod = LoadLibraryW(path.c_str());
    if (!mod) return false;
    // 唯一导出：插件信息（按序号 1 取，避免中文导出名编码差异）
    FARPROC infoProc = GetProcAddress(mod, MAKEINTRESOURCEA(1));
    if (!infoProc) infoProc = GetProcAddress(mod, "插件信息");
    if (!infoProc) { FreeLibrary(mod); return false; }

    static char buf[65536];
    buf[0] = 0;
    int infoPtr = SehCall0((int)(intptr_t)infoProc);
    if (SehReadStr(infoPtr, buf, sizeof(buf)) <= 0) { FreeLibrary(mod); return false; }
    std::string raw(buf);
    if (raw.empty()) { FreeLibrary(mod); return false; }

    std::string json = raw;
    std::string decoded = B64Decode(raw);
    if (!decoded.empty() && decoded.find('{') != std::string::npos) json = decoded;

    MiniJson cfg;
    if (!cfg.Parse(json)) { FreeLibrary(mod); return false; }

    Plugin p;
    p.file = path;
    p.name = BaseNameNoExt(path);
    p.mod = mod;
    std::string infoB64 = cfg.Get("info");
    if (!infoB64.empty()) {
        std::string info = B64Decode(infoB64);
        if (info.empty()) info = infoB64;
        p.descGbk = info;
    }
    for (auto& k : cfg.Arr("url")) p.keywords.push_back(k);
    p.auth = cfg.Arr("auth");

    auto ptrOf = [&](const char* name) -> int {
        std::string v = cfg.Get(name);
        if (v.empty()) return 0;
        return (int)strtoul(v.c_str(), nullptr, 10);
    };
    int startPtr = ptrOf("start"), closePtr = ptrOf("close");
    int m3u8Ptr = ptrOf("m3u8"), tsPtr = ptrOf("ts"), decPtr = ptrOf("decrypt"), keyPtr = ptrOf("key");
    int menuPtr = ptrOf("menu"), optPtr = ptrOf("option"), actPtr = ptrOf("menu_action");
    p.start = (FnBool)(intptr_t)startPtr;
    p.close = (FnBool)(intptr_t)closePtr;
    p.m3u8 = (FnStr2)(intptr_t)m3u8Ptr;
    p.ts = (FnStr3)(intptr_t)tsPtr;
    p.decrypt = (FnStr3)(intptr_t)decPtr;
    p.key = (FnStr3)(intptr_t)keyPtr;
    p.menu = (FnVoid)(intptr_t)menuPtr;
    p.option = (FnInt1)(intptr_t)optPtr;
    p.menuAction = (FnInt1)(intptr_t)actPtr;
    p.api2 = cfg.Get("api") == "2";

    if (p.start) {
        p.started = SehCall0((int)(intptr_t)p.start) != 0;
    } else {
        p.started = true;
    }
    if (!p.started) { FreeLibrary(mod); return false; }

    // 只有声明 api=2 的插件才走重制版原生接口；旧版 EasyLanguage
    // 插件的增强接口依赖易语言对象/虚表，不能把 C 结构体直接传进去。
    if (p.api2) {
        if (p.option) SehCallInt1((int)(intptr_t)p.option, (int)(intptr_t)&g_hostApi);
        if (p.menu) {
            g_menuOwner = &p;
            p.menus.clear();
            SehCallVoid((int)(intptr_t)p.menu);
            g_menuOwner = nullptr;
        }
    }

    g_plugins.push_back(p);
    return true;
}

static void ScanDir(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        std::wstring low = name;
        for (auto& c : low) c = (wchar_t)towlower(c);
        if (low.size() > 4 && (low.substr(low.size() - 4) == L".dxy" || low.substr(low.size() - 4) == L".dll")) {
            LoadOne(dir + L"\\" + name);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static std::string CallStr2(FnStr2 fn, const std::string& a, const std::string& b) {
    if (!fn) return "";
    static char out[65536];
    out[0] = 0;
    if (SehCall2((int)(intptr_t)fn, a.c_str(), b.c_str(), out, sizeof(out)) < 0) return "";
    return std::string(out);
}
static std::string CallStr3(FnStr3 fn, const std::string& a, const std::string& b, const std::string& c) {
    if (!fn) return "";
    static char out[65536];
    out[0] = 0;
    if (SehCall3((int)(intptr_t)fn, a.c_str(), b.c_str(), c.c_str(), out, sizeof(out)) < 0) return "";
    return std::string(out);
}

static void HandleLine(const std::string& line) {
    std::vector<std::string> tok;
    size_t i = 0;
    while (i <= line.size()) {
        size_t sp = line.find(' ', i);
        if (sp == std::string::npos) { tok.push_back(line.substr(i)); break; }
        tok.push_back(line.substr(i, sp - i));
        i = sp + 1;
    }
    if (tok.empty()) return;
    const std::string& cmd = tok[0];
    if (cmd == "QUIT") { Emit("R 1 " + B64Encode("bye")); exit(0); }
    if (cmd == "PING") { Emit("R 1 " + B64Encode("pong")); return; }

    if (cmd == "POLL") {
        std::string all;
        while (!g_events.empty()) {
            const PluginEvent& e = g_events.front();
            if (!all.empty()) all.push_back('\x1e');
            if (e.type == 0) {
                all += "LOG\x1f" + std::to_string(e.level) + "\x1f" + e.text;
            } else {
                all += "ADD\x1f" + e.url + "\x1f" + e.name + "\x1f" + e.headers;
            }
            g_events.pop_front();
        }
        Emit("R 1 " + B64Encode(all));
        return;
    }
    if (cmd == "MENUS") {
        std::string all;
        for (size_t i = 0; i < g_plugins.size(); ++i) {
            for (auto& m : g_plugins[i].menus) {
                if (!all.empty()) all.push_back('\x1e');
                all += std::to_string(i) + "\x1f" + std::to_string(m.id) + "\x1f" + m.text;
            }
        }
        Emit("R 1 " + B64Encode(all));
        return;
    }

    if (tok.size() < 2) { Emit("R 0 " + B64Encode("bad request")); return; }
    int idx = atoi(tok[1].c_str());
    if (idx < 0 || idx >= (int)g_plugins.size()) { Emit("R 0 " + B64Encode("no such plugin")); return; }
    Plugin& p = g_plugins[idx];

    if (cmd == "ACT" && tok.size() >= 3) {
        int id = atoi(tok[2].c_str());
        int ok = p.menuAction ? SehCallInt1((int)(intptr_t)p.menuAction, id) : 0;
        Emit(std::string("R ") + (ok ? "1" : "0") + " " + B64Encode(ok ? "ok" : "no action"));
        return;
    }

    if (cmd == "M3U8" && tok.size() >= 4) {
        std::string u8 = B64Decode(tok[2]);
        std::string h8 = tok.size() > 3 ? B64Decode(tok[3]) : "";
        std::string u = Utf8ToGbk(u8), h = Utf8ToGbk(h8);
        std::string out = CallStr2(p.m3u8, u, h);
        Emit("R 1 " + B64Encode(GbkToUtf8(out)));
        return;
    }
    if (cmd == "TS" && tok.size() >= 5) {
        std::string u = Utf8ToGbk(B64Decode(tok[2]));
        std::string d = Utf8ToGbk(B64Decode(tok[3]));
        std::string h = Utf8ToGbk(B64Decode(tok[4]));
        std::string out = CallStr3(p.ts, u, d, h);
        Emit("R 1 " + B64Encode(GbkToUtf8(out)));
        return;
    }
    if (cmd == "KEY" && tok.size() >= 5) {
        std::string u = Utf8ToGbk(B64Decode(tok[2]));
        std::string h = Utf8ToGbk(B64Decode(tok[3]));
        std::string d = Utf8ToGbk(B64Decode(tok[4]));
        std::string out = CallStr3(p.key, u, h, d);
        Emit("R 1 " + B64Encode(GbkToUtf8(out)));
        return;
    }
    if (cmd == "DEC" && tok.size() >= 5) {
        std::string path = Utf8ToGbk(B64Decode(tok[2]));
        std::string iv = Utf8ToGbk(B64Decode(tok[3]));
        std::string key = Utf8ToGbk(B64Decode(tok[4]));
        int ok = SehCallDec((int)(intptr_t)p.decrypt, path.c_str(), iv.c_str(), key.c_str());
        Emit(std::string("R ") + (ok ? "1" : "0") + " " + B64Encode(ok ? "ok" : "fail"));
        return;
    }
    if (cmd == "MENU") {
        int ok = SehCallVoid((int)(intptr_t)p.menu);
        Emit(std::string("R ") + (ok ? "1" : "0") + " " + B64Encode(ok ? "ok" : "no menu"));
        return;
    }
    Emit("R 0 " + B64Encode("unknown command"));
}

static std::string MetaTok(const std::string& s) {
    // 空字段不能用空 token 表示，否则主程序的空格分词会错位。
    return s.empty() ? "-" : B64Encode(s);
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(65001);
    std::wstring dir;
    if (argc >= 3 && std::string(argv[1]) == "--dir") {
        std::string u8 = argv[2];
        int n = MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), (int)u8.size(), nullptr, 0);
        dir.assign(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), (int)u8.size(), &dir[0], n);
    }
    if (dir.empty()) {
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring path = exe;
        size_t slash = path.find_last_of(L"\\/");
        dir = (slash == std::wstring::npos ? L"." : path.substr(0, slash)) + L"\\plugin";
    }

    ScanDir(dir);

    std::string meta;
    for (size_t i = 0; i < g_plugins.size(); ++i) {
        Plugin& p = g_plugins[i];
        std::string kw;
        for (size_t j = 0; j < p.keywords.size(); ++j) {
            if (j) kw.push_back('\x1f');
            kw += p.keywords[j];
        }
        std::string auth;
        for (size_t j = 0; j < p.auth.size(); ++j) {
            if (j) auth.push_back(',');
            auth += p.auth[j];
        }
        meta += "P " + std::to_string(i) + " " + MetaTok(WideToUtf8(p.name)) + " " +
            MetaTok(GbkToUtf8(p.descGbk)) + " " + MetaTok(GbkToUtf8(kw)) + " " +
            MetaTok(auth) + " " + (p.started ? "1" : "0") + " " + MetaTok(WideToUtf8(p.file)) +
            " " + (p.api2 ? "1" : "0") + "\n";
    }
    meta += "READY " + std::to_string(g_plugins.size()) + "\n";
    fwrite(meta.data(), 1, meta.size(), stdout);
    fflush(stdout);

    char buf[8192];
    std::string pending;
    while (fgets(buf, sizeof(buf), stdin)) {
        pending += buf;
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) HandleLine(line);
        }
    }
    // 主程序退出，卸载插件
    for (auto& p : g_plugins) {
        if (p.close) SehCall0((int)(intptr_t)p.close);
        if (p.mod) FreeLibrary(p.mod);
    }
    return 0;
}




