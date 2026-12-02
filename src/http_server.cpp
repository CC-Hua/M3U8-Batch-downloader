#include "http_server.h"
#include <sstream>

static bool SendAll(SOCKET s, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        int n = send(s, data.data() + off, (int)(data.size() - off), 0);
        if (n <= 0) return false;
        off += n;
    }
    return true;
}
static std::string Response(const std::string& body, int code = 200, const char* ctype = "application/json; charset=UTF-8") {
    std::ostringstream os;
    os << "HTTP/1.1 " << code << (code == 200 ? " OK" : " Not Found") << "\r\n";
    os << "Content-Type: " << ctype << "\r\n";
    os << "Content-Length: " << body.size() << "\r\n";
    os << "Connection: close\r\n\r\n";
    os << body;
    return os.str();
}
static std::map<std::string, std::string> ParseForm(const std::string& body) {
    std::map<std::string, std::string> out;
    size_t p = 0;
    while (p < body.size()) {
        size_t amp = body.find('&', p);
        std::string kv = body.substr(p, amp == std::string::npos ? std::string::npos : amp - p);
        size_t eq = kv.find('=');
        if (eq != std::string::npos) out[kv.substr(0, eq)] = UrlDecode(kv.substr(eq + 1));
        p = amp == std::string::npos ? body.size() : amp + 1;
    }
    return out;
}

HttpServer::HttpServer() {}
HttpServer::~HttpServer() { Stop(); }

bool HttpServer::Start(HWND notifyWnd, int& port, std::wstring& err) {
    notify_ = notifyWnd;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { err = L"WSAStartup 失败"; return false; }
    for (int p = 8787; p <= 8790; ++p) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) continue;
        BOOL exclusive = TRUE;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&exclusive, sizeof(exclusive));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons((u_short)p);
        if (bind(s, (sockaddr*)&addr, sizeof(addr)) == 0 && listen(s, SOMAXCONN) == 0) {
            listen_ = s;
            port_ = p;
            break;
        }
        closesocket(s);
    }
    if (listen_ == INVALID_SOCKET) {
        WSACleanup();
        err = L"HTTP 端口 8787-8790 均被占用";
        return false;
    }
    stop_ = false;
    thread_.Start([this]() { AcceptLoop(); });
    port = port_;
    return true;
}
void HttpServer::Stop() {
    if (stop_.exchange(true)) return;
    if (listen_ != INVALID_SOCKET) { closesocket(listen_); listen_ = INVALID_SOCKET; }
    if (thread_.Joinable()) thread_.Join();
    WSACleanup();
}
void HttpServer::AcceptLoop() {
    while (!stop_) {
        fd_set rf; FD_ZERO(&rf); FD_SET(listen_, &rf);
        timeval tv{ 0, 200000 };
        int n = select(0, &rf, nullptr, nullptr, &tv);
        if (n <= 0) continue;
        SOCKET c = accept(listen_, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        HandleClient(c);
        closesocket(c);
    }
}
std::string HttpServer::BuildInfo() {
    if (infoProvider_) {
        std::string s = infoProvider_();
        if (!s.empty()) return s;
    }
    return "{\"ver\":148.0508,\"queueTotalReal\":0,\"queueTotal\":0,\"failTotal\":0,\"executing\":{}}";
}
void HttpServer::HandleClient(SOCKET s) {
    std::string req;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    while (req.size() < 2 * 1024 * 1024) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, n);
        headerEnd = req.find("\r\n\r\n");
        if (headerEnd != std::string::npos) break;
    }
    if (headerEnd == std::string::npos) return;
    std::string head = req.substr(0, headerEnd);
    std::string body = req.substr(headerEnd + 4);
    std::string method, path, version;
    std::istringstream hs(head);
    hs >> method >> path >> version;
    std::map<std::string, std::string> headers;
    std::string line;
    std::getline(hs, line);
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t c = line.find(':');
        if (c != std::string::npos) {
            std::string k = line.substr(0, c);
            for (auto& ch : k) ch = (char)tolower(ch);
            std::string v = line.substr(c + 1);
            while (!v.empty() && (v[0] == ' ' || v[0] == '\t')) v.erase(0, 1);
            headers[k] = v;
        }
    }
    size_t contentLen = 0;
    auto it = headers.find("content-length");
    if (it != headers.end()) contentLen = (size_t)atoi(it->second.c_str());
    while (body.size() < contentLen && req.size() < 4 * 1024 * 1024) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        body.append(buf, n);
        req.append(buf, n);
    }
    size_t q = path.find('?');
    std::string route = q == std::string::npos ? path : path.substr(0, q);
    std::string query = q == std::string::npos ? "" : path.substr(q + 1);
    if (route == "/info") {
        SendAll(s, Response(BuildInfo(), 200, "application/json; charset=UTF-8"));
        return;
    }
    if (route == "/enablelog" || route == "/enablelog/") {
        // 原版 /enablelog：开启/关闭日志文件写入。兼容 ?enable=1、?log=1、?1、?0，
        // 以及 POST 表单 enable=0/1；不带参数时默认开启。
        bool enable = true;
        auto apply = [&](const std::map<std::string, std::string>& form, const std::string& raw) {
            auto val = [&](const char* key, bool& found) -> std::string {
                auto it = form.find(key);
                if (it == form.end()) return std::string();
                found = true;
                return it->second;
            };
            bool found = false;
            std::string v = val("enable", found);
            if (!found) v = val("log", found);
            if (!found) v = val("e", found);
            if (!found) {
                if (raw == "0" || raw == "false" || raw == "off") { enable = false; return; }
                if (!raw.empty() && raw.find('=') == std::string::npos) { enable = true; return; }
                return;
            }
            std::string lv = v;
            for (auto& ch : lv) ch = (char)tolower(ch);
            enable = !(lv == "0" || lv == "false" || lv == "off" || lv == "no");
        };
        if (!query.empty()) apply(ParseForm(query), query);
        if (method == "POST" && !body.empty()) apply(ParseForm(body), body);
        if (logHandler_) logHandler_(enable);
        std::string resp = std::string("{\"stat\":true,\"message\":\"success\",\"code\":0,\"data\":{\"enable\":") +
            (enable ? "true" : "false") + "}}";
        SendAll(s, Response(resp));
        return;
    }
    if (route == "/" && method == "POST") {
        std::map<std::string, std::string> form = ParseForm(body);
        std::string data = form.count("data") ? form["data"] : "";
        int type = 0;
        if (form.count("type")) type = atoi(form["type"].c_str());
        if (data.empty() && !body.empty() && body.rfind("data=", 0) != 0) {
            data = body;
        }
        std::wstring err;
        bool ok = ProcessData(data, type, err);
        std::string resp;
        if (ok) resp = "{\"stat\":true,\"message\":\"success\",\"code\":0,\"data\":null}";
        else resp = "{\"stat\":false,\"message\":\"" + WideToUtf8(JsonEscapeW(err.empty() ? L"The command does not exist" : err)) + "\",\"code\":0,\"data\":null}";
        SendAll(s, Response(resp));
        return;
    }
    if (route == "/") {
        SendAll(s, Response("{\"stat\":false,\"message\":\"The command does not exist\",\"code\":0,\"data\":null}"));
        return;
    }
    SendAll(s, Response("{\"stat\":false,\"message\":\"Not Found\",\"code\":404,\"data\":null}", 404));
}
bool HttpServer::ProcessData(const std::string& data, int type, std::wstring& err) {
    std::string raw;
    if (type == 2) raw = data;
    else {
        raw = Base64Decode(data);
        if (raw.empty() && !data.empty() && data[0] == '#') raw = data;
        if (raw.empty() && !data.empty() && data.find(',') != std::string::npos) raw = data;
    }
    if (raw.empty()) { err = L"数据为空或 base64 解码失败"; return false; }
    std::wstring text = GbkToWide(raw);
    if (text.empty()) text = Utf8ToWide(raw);
    bool any = false;
    std::wstring currentOut, currentKey;
    std::vector<std::wstring> currentHeaders;
    bool currentIgnore = false;
    {
        Guard lk(cfgMu_);
        currentOut = defaultOutput_;
        currentKey = defaultKey_;
        currentHeaders = defaultHeaders_;
        currentIgnore = defaultIgnoreFail_;
    }
    std::vector<std::wstring> lines = SplitW(text, L'\n');
    for (auto& rawLine : lines) {
        std::wstring line = TrimW(rawLine);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.empty()) continue;
        if (line[0] == L'#') {
            std::wstring lower = ToLowerW(line);
            if (lower.rfind(L"#nfail", 0) == 0) {
                size_t comma = line.find(L',');
                bool v = comma == std::wstring::npos || TrimW(line.substr(comma + 1)) == L"1";
                currentIgnore = v;
                {
                    Guard lk(cfgMu_);
                    defaultIgnoreFail_ = v;
                }
                if (configHandler_) configHandler_(v);
                any = true;
            } else if (lower.rfind(L"#out", 0) == 0) {
                size_t comma = line.find(L',');
                if (comma != std::wstring::npos) {
                    currentOut = TrimW(line.substr(comma + 1));
                    Guard lk(cfgMu_);
                    defaultOutput_ = currentOut;
                    any = true;
                }
            } else if (lower.rfind(L"#head", 0) == 0) {
                size_t comma = line.find(L',');
                if (comma != std::wstring::npos) {
                    std::wstring h = TrimW(line.substr(comma + 1));
                    currentHeaders.clear();
                    for (auto& p : SplitW(h, L'|')) if (!TrimW(p).empty()) currentHeaders.push_back(TrimW(p));
                    Guard lk(cfgMu_);
                    defaultHeaders_ = currentHeaders;
                    any = true;
                }
            } else if (lower.rfind(L"#key", 0) == 0) {
                size_t comma = line.find(L',');
                if (comma != std::wstring::npos) {
                    currentKey = TrimW(line.substr(comma + 1));
                    Guard lk(cfgMu_);
                    defaultKey_ = currentKey;
                    any = true;
                }
            }
            continue;
        }
        size_t comma = line.find(L',');
        std::wstring name, url;
        if (comma == std::wstring::npos) {
            url = TrimW(line);
        } else {
            name = TrimW(line.substr(0, comma));
            url = TrimW(line.substr(comma + 1));
        }
        if (url.empty()) continue;
        HttpTask* t = new HttpTask();
        t->name = name;
        t->url = url;
        t->outputDir = currentOut;
        t->customKey = currentKey;
        t->headers = currentHeaders;
        t->ignoreFail = currentIgnore;
        if (taskHandler_) taskHandler_(t);
        else delete t;
        any = true;
    }
    if (!any) { err = L"The command does not exist"; return false; }
    return true;
}
