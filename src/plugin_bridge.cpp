#include "plugin_bridge.h"

PluginBridge& PluginBridge::Inst() {
    static PluginBridge inst;
    return inst;
}

static std::string B64(const std::wstring& s) {
    return Base64Encode(WideToUtf8(s));
}
static std::wstring UnB64(const std::string& s) {
    if (s == "-" || s.empty()) return L"";
    return Utf8ToWide(Base64Decode(s));
}
static std::vector<std::string> SplitSpaces(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        size_t st = i;
        while (i < s.size() && s[i] != ' ') ++i;
        if (i > st) out.push_back(s.substr(st, i - st));
    }
    return out;
}

bool PluginBridge::Start() {
    Guard g(mu_);
    if (running_) return true;
    lastError_.clear();
    std::wstring host = JoinPath(GetExeDir(), L"plugin_host.exe");
    hostFound_ = FileExists(host);
    if (!hostFound_) {
        lastError_ = L"未找到 plugin_host.exe";
        return false;
    }
    std::wstring dir = JoinPath(GetExeDir(), L"plugin");
    EnsureDir(dir);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
    if (!CreatePipe(&inR, &inW, &sa, 0)) { lastError_ = L"CreatePipe 失败"; return false; }
    if (!CreatePipe(&outR, &outW, &sa, 0)) {
        CloseHandle(inR); CloseHandle(inW);
        lastError_ = L"CreatePipe 失败";
        return false;
    }
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = inR;
    si.hStdOutput = outW;
    si.hStdError = outW;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + host + L"\" --dir \"" + dir + L"\"";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(0);
    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(inR);
    CloseHandle(outW);
    if (!ok) {
        CloseHandle(inW);
        CloseHandle(outR);
        lastError_ = L"启动 plugin_host.exe 失败";
        return false;
    }
    CloseHandle(pi.hThread);
    read_ = outR;
    write_ = inW;
    proc_ = pi.hProcess;
    buf_.clear();
    items_.clear();

    // 读取插件清单，直到 READY n
    bool ready = false;
    for (int i = 0; i < 512; ++i) {
        std::string line;
        if (!ReadLine(line, 20000)) break;
        if (line.rfind("READY", 0) == 0) { ready = true; break; }
        if (line.rfind("P ", 0) == 0) ParseMeta(line);
    }
    if (!ready) {
        lastError_ = L"插件宿主没有返回 READY";
        if (proc_) { TerminateProcess(proc_, 0); CloseHandle(proc_); proc_ = nullptr; }
        if (read_) { CloseHandle(read_); read_ = nullptr; }
        if (write_) { CloseHandle(write_); write_ = nullptr; }
        return false;
    }
    running_ = true;
    return true;
}

void PluginBridge::Stop() {
    Guard g(mu_);
    if (write_) {
        std::string q = "QUIT\n";
        DWORD written = 0;
        WriteFile(write_, q.data(), (DWORD)q.size(), &written, nullptr);
    }
    if (proc_) {
        if (WaitForSingleObject(proc_, 1500) != WAIT_OBJECT_0) TerminateProcess(proc_, 0);
    }
    if (read_) { CloseHandle(read_); read_ = nullptr; }
    if (write_) { CloseHandle(write_); write_ = nullptr; }
    if (proc_) { CloseHandle(proc_); proc_ = nullptr; }
    running_ = false;
    buf_.clear();
}

void PluginBridge::ParseMeta(const std::string& line) {
    auto tok = SplitSpaces(line);
    if (tok.size() < 7) return;
    PluginItem it;
    it.name = UnB64(tok[2]);
    it.desc = UnB64(tok[3]);
    std::wstring kw = UnB64(tok[4]);
    if (!kw.empty()) it.keywords = SplitW(kw, L'\x1f');
    std::wstring auth = UnB64(tok[5]);
    if (!auth.empty()) it.auth = SplitW(auth, L',');
    it.started = tok[6] == "1";
    it.file = tok.size() >= 8 ? UnB64(tok[7]) : it.name + L".dxy";
    it.api2 = tok.size() >= 9 && tok[8] == "1";
    items_.push_back(it);
}

bool PluginBridge::WriteAll(const std::string& data) {
    if (!write_) return false;
    size_t off = 0;
    while (off < data.size()) {
        DWORD written = 0;
        if (!WriteFile(write_, data.data() + off, (DWORD)(data.size() - off), &written, nullptr) || written == 0) return false;
        off += written;
    }
    return true;
}

bool PluginBridge::ReadLine(std::string& line, DWORD timeoutMs) {
    ULONGLONG start = GetTickCount64();
    for (;;) {
        size_t nl = buf_.find('\n');
        if (nl != std::string::npos) {
            line = buf_.substr(0, nl);
            buf_.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return true;
        }
        if (!read_) return false;
        DWORD avail = 0;
        if (!PeekNamedPipe(read_, nullptr, 0, nullptr, &avail, nullptr)) return false;
        if (avail == 0) {
            if (GetTickCount64() - start > timeoutMs) return false;
            Sleep(1);
            continue;
        }
        char tmp[4096];
        DWORD n = 0;
        if (!ReadFile(read_, tmp, sizeof(tmp), &n, nullptr) || n == 0) return false;
        buf_.append(tmp, n);
    }
}

bool PluginBridge::Request(const std::string& cmd, std::string& resp) {
    if (!running_ || !write_) return false;
    std::string line;
    if (!ReadLine(line, 0)) { /* 清掉残留响应 */ }
    if (!WriteAll(cmd + "\n")) return false;
    if (!ReadLine(line, 20000)) {
        lastError_ = L"插件宿主无响应";
        return false;
    }
    if (line.rfind("R ", 0) != 0) return false;
    auto tok = SplitSpaces(line);
    if (tok.size() < 2) return false;
    resp = tok.size() >= 3 ? Base64Decode(tok[2]) : "";
    return tok[1] == "1";
}

std::vector<PluginItem> PluginBridge::Items() const {
    Guard g(mu_);
    return items_;
}
int PluginBridge::Count() const {
    Guard g(mu_);
    return (int)items_.size();
}

std::wstring PluginBridge::LastError() const {
    Guard g(mu_);
    return lastError_;
}

bool PluginBridge::EventLocked(int idx, const wchar_t* event) const {
    if (idx < 0 || idx >= (int)items_.size()) return false;
    for (auto& a : items_[idx].auth) if (a == event) return true;
    return false;
}

bool PluginBridge::HasEvent(int idx, const wchar_t* event) const {
    Guard g(mu_);
    return EventLocked(idx, event);
}

std::wstring PluginBridge::RewritePlaylist(const std::wstring& url, const std::vector<std::wstring>& headers, int* pluginIndex) {
    Guard g(mu_);
    if (!running_) return L"";
    std::wstring low = ToLowerW(url);
    for (size_t i = 0; i < items_.size(); ++i) {
        auto& it = items_[i];
        if (!EventLocked((int)i, L"m3u8")) continue;
        if (it.keywords.empty()) continue;
        bool hit = false;
        for (auto& k : it.keywords) {
            if (!k.empty() && low.find(ToLowerW(k)) != std::wstring::npos) { hit = true; break; }
        }
        if (!hit) continue;
        std::wstring hdr;
        for (size_t j = 0; j < headers.size(); ++j) {
            if (j) hdr += L"\r\n";
            hdr += headers[j];
        }
        std::string resp;
        std::string cmd = "M3U8 " + std::to_string(i) + " " + B64(url) + " " + B64(hdr);
        if (!Request(cmd, resp)) continue;
        std::wstring out = Utf8ToWide(resp);
        if (out.empty()) continue;
        items_[i].takeovers++;
        if (pluginIndex) *pluginIndex = (int)i;
        return out;
    }
    return L"";
}

static std::wstring DomainOf(const std::wstring& url) {
    ParsedUrl p;
    if (!ParseUrl(url, p) || p.host.empty()) return L"";
    std::wstring d = p.host;
    if (p.port > 0) d += L":" + std::to_wstring(p.port);
    return d;
}

std::wstring PluginBridge::RewriteTs(const std::wstring& url, const std::wstring& domain, const std::vector<std::wstring>& headers, int pluginIndex) {
    Guard g(mu_);
    if (!running_ || pluginIndex < 0 || pluginIndex >= (int)items_.size()) return L"";
    if (!EventLocked(pluginIndex, L"ts")) return L"";
    std::wstring hdr;
    for (size_t j = 0; j < headers.size(); ++j) {
        if (j) hdr += L"\r\n";
        hdr += headers[j];
    }
    std::string resp;
    std::string cmd = "TS " + std::to_string(pluginIndex) + " " + B64(url) + " " + B64(domain.empty() ? DomainOf(url) : domain) + " " + B64(hdr);
    if (!Request(cmd, resp)) return L"";
    std::wstring out = Utf8ToWide(resp);
    if (!out.empty()) items_[pluginIndex].rewrites++;
    return out;
}

std::wstring PluginBridge::RewriteKey(const std::wstring& url, const std::vector<std::wstring>& headers, const std::wstring& domain, int pluginIndex) {
    Guard g(mu_);
    if (!running_ || pluginIndex < 0 || pluginIndex >= (int)items_.size()) return L"";
    if (!EventLocked(pluginIndex, L"key")) return L"";
    std::wstring hdr;
    for (size_t j = 0; j < headers.size(); ++j) {
        if (j) hdr += L"\r\n";
        hdr += headers[j];
    }
    std::string resp;
    std::string cmd = "KEY " + std::to_string(pluginIndex) + " " + B64(url) + " " + B64(hdr) + " " + B64(domain.empty() ? DomainOf(url) : domain);
    if (!Request(cmd, resp)) return L"";
    std::wstring out = Utf8ToWide(resp);
    if (!out.empty()) items_[pluginIndex].rewrites++;
    return out;
}

bool PluginBridge::DecryptFile(const std::wstring& path, const std::wstring& ivHex, const std::wstring& keyHex, int pluginIndex) {
    Guard g(mu_);
    if (!running_ || pluginIndex < 0 || pluginIndex >= (int)items_.size()) return false;
    if (!EventLocked(pluginIndex, L"decrypt")) return false;
    std::string resp;
    std::string cmd = "DEC " + std::to_string(pluginIndex) + " " + B64(path) + " " + B64(ivHex) + " " + B64(keyHex);
    if (!Request(cmd, resp)) return false;
    items_[pluginIndex].decrypts++;
    return true;
}

bool PluginBridge::CallMenu(int pluginIndex) {
    Guard g(mu_);
    if (!running_ || pluginIndex < 0 || pluginIndex >= (int)items_.size()) return false;
    std::string resp;
    return Request("MENU " + std::to_string(pluginIndex), resp);
}

std::vector<PluginMenuEntry> PluginBridge::Menus() {
    Guard g(mu_);
    std::vector<PluginMenuEntry> out;
    if (!running_) return out;
    std::string resp;
    if (!Request("MENUS", resp)) return out;
    std::wstring text = Utf8ToWide(resp);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L'\x1e', pos);
        std::wstring one = text.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
        if (!one.empty()) {
            auto parts = SplitW(one, L'\x1f');
            if (parts.size() >= 3) {
                PluginMenuEntry e;
                e.plugin = _wtoi(parts[0].c_str());
                e.id = _wtoi(parts[1].c_str());
                e.text = parts[2];
                out.push_back(e);
            }
        }
        if (end == std::wstring::npos) break;
        pos = end + 1;
    }
    return out;
}

bool PluginBridge::InvokeMenu(int pluginIndex, int itemId) {
    Guard g(mu_);
    if (!running_ || pluginIndex < 0 || pluginIndex >= (int)items_.size()) return false;
    std::string resp;
    return Request("ACT " + std::to_string(pluginIndex) + " " + std::to_string(itemId), resp);
}

bool PluginBridge::PollEvents(std::vector<PluginEvent>& events) {
    Guard g(mu_);
    if (!running_) return false;
    std::string resp;
    if (!Request("POLL", resp)) return false;
    std::wstring text = Utf8ToWide(resp);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L'\x1e', pos);
        std::wstring one = text.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
        if (!one.empty()) {
            auto parts = SplitW(one, L'\x1f');
            PluginEvent e;
            if (parts.size() >= 2 && parts[0] == L"LOG") {
                e.type = 0;
                e.level = _wtoi(parts[1].c_str());
                e.text = parts.size() >= 3 ? parts[2] : L"";
                events.push_back(e);
            } else if (parts.size() >= 4 && parts[0] == L"ADD") {
                e.type = 1;
                e.url = parts[1];
                e.name = parts[2];
                e.headers = parts[3];
                events.push_back(e);
            }
        }
        if (end == std::wstring::npos) break;
        pos = end + 1;
    }
    return true;
}

