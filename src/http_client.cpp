#include "http_client.h"
#include <sstream>

static Mutex g_proxyMu;
static std::wstring g_proxy;

void SetHttpProxy(const std::wstring& proxy) {
    Guard lk(g_proxyMu);
    g_proxy = proxy;
}
std::wstring GetHttpProxy() {
    Guard lk(g_proxyMu);
    return g_proxy;
}

struct WinHttpHandle {
    HINTERNET h = nullptr;
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
};

static int g_timeoutMs = 30000;
void SetHttpTimeoutMs(int ms) { if (ms < 5000) ms = 5000; if (ms > 300000) ms = 300000; g_timeoutMs = ms; }

static bool SetTimeouts(HINTERNET h) {
    int connectMs = g_timeoutMs < 15000 ? g_timeoutMs : 15000;
    return WinHttpSetTimeouts(h, connectMs, connectMs, g_timeoutMs, g_timeoutMs) != FALSE;
}
static bool OpenSession(WinHttpHandle& session, bool direct = false) {
    session.h = WinHttpOpen(L"M3U8Rewrite/0.0.1", direct ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) return false;
    SetTimeouts(session.h);
    std::wstring proxy = GetHttpProxy();
    if (!direct && !proxy.empty()) {
        WINHTTP_PROXY_INFO pi{};
        pi.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        pi.lpszProxy = const_cast<wchar_t*>(proxy.c_str());
        pi.lpszProxyBypass = nullptr;
        WinHttpSetOption(session.h, WINHTTP_OPTION_PROXY, &pi, sizeof(pi));
    }
    return true;
}
static bool OpenRequest(WinHttpHandle& session, WinHttpHandle& connect, WinHttpHandle& request, const std::wstring& url, const std::wstring& method, std::wstring& err) {
    ParsedUrl pu;
    if (!ParseUrl(url, pu)) { err = L"链接格式无效"; return false; }
    connect.h = WinHttpConnect(session.h, pu.host.c_str(), (INTERNET_PORT)pu.port, 0);
    if (!connect.h) { err = L"连接服务器失败"; return false; }
    request.h = WinHttpOpenRequest(connect.h, method.c_str(), pu.pathQuery.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, pu.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) { err = L"创建 HTTP 请求失败"; return false; }
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    return true;
}
static void AddDefaultHeaders(HINTERNET req, const std::vector<std::wstring>& headers) {
    bool hasUA = false;
    for (auto& h : headers) {
        std::wstring t = TrimW(h);
        if (t.empty()) continue;
        if (ToLowerW(t).find(L"user-agent:") == 0) hasUA = true;
        WinHttpAddRequestHeaders(req, t.c_str(), (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!hasUA) {
        WinHttpAddRequestHeaders(req, L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Safari/537.36", (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD);
    }
    WinHttpAddRequestHeaders(req, L"Accept: */*", (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD);
    WinHttpAddRequestHeaders(req, L"Accept-Encoding: identity", (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD);
}
static bool ReadAll(HINTERNET req, std::string& body, size_t maxBody, int64_t& total, ProgressFn progress, std::wstring& err) {
    body.clear();
    total = -1;
    DWORD clen = 0; DWORD sz = sizeof(clen);
    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &clen, &sz, WINHTTP_NO_HEADER_INDEX))
        total = (int64_t)clen;
    int64_t received = 0;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) { err = L"读取响应失败"; return false; }
        if (avail == 0) break;
        if (avail > 4 * 1024 * 1024) avail = 4 * 1024 * 1024;
        size_t old = body.size();
        body.resize(old + avail);
        DWORD rd = 0;
        if (!WinHttpReadData(req, body.data() + old, avail, &rd)) { err = L"读取响应数据失败"; return false; }
        body.resize(old + rd);
        received += rd;
        if (maxBody && body.size() > maxBody) { err = L"响应内容过大"; return false; }
        if (progress && !progress(received, total)) { err = L"已取消"; return false; }
    }
    return true;
}
static bool QueryStatus(HINTERNET req, int& status, std::wstring& err) {
    DWORD code = 0; DWORD sz = sizeof(code);
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX)) {
        err = L"读取 HTTP 状态失败"; return false;
    }
    status = (int)code;
    return true;
}
static std::wstring QueryFinalUrl(HINTERNET req) {
    DWORD sz = 0;
    WinHttpQueryOption(req, WINHTTP_OPTION_URL, nullptr, &sz);
    if (!sz) return L"";
    std::wstring s(sz / sizeof(wchar_t) + 1, L'\0');
    if (WinHttpQueryOption(req, WINHTTP_OPTION_URL, s.data(), &sz)) { s.resize(sz / sizeof(wchar_t)); return s; }
    return L"";
}
static bool Receive(HINTERNET req, int& status, std::wstring& finalUrl, std::wstring& err) {
    if (!WinHttpReceiveResponse(req, nullptr)) { err = L"接收 HTTP 响应失败"; return false; }
    if (!QueryStatus(req, status, err)) return false;
    finalUrl = QueryFinalUrl(req);
    return true;
}

bool HttpGet(const std::wstring& url, const std::vector<std::wstring>& headers, HttpResult& out, std::wstring& err, size_t maxBody, ProgressFn progress) {
    out = HttpResult{};
    WinHttpHandle session, connect, request;
    if (!OpenSession(session)) { err = L"初始化 WinHTTP 失败"; return false; }
    if (!OpenRequest(session, connect, request, url, L"GET", err)) return false;
    AddDefaultHeaders(request.h, headers);
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) { err = L"发送 HTTP 请求失败"; return false; }
    if (!Receive(request.h, out.status, out.finalUrl, err)) return false;
    if (!ReadAll(request.h, out.body, maxBody, out.contentLength, progress, err)) return false;
    return true;
}

bool HttpPostForm(const std::wstring& url, const std::string& form, HttpResult& out, std::wstring& err) {
    out = HttpResult{};
    WinHttpHandle session, connect, request;
    if (!OpenSession(session)) { err = L"初始化 WinHTTP 失败"; return false; }
    if (!OpenRequest(session, connect, request, url, L"POST", err)) return false;
    std::vector<std::wstring> hdr = { L"Content-Type: application/x-www-form-urlencoded" };
    AddDefaultHeaders(request.h, hdr);
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (LPVOID)form.data(), (DWORD)form.size(), (DWORD)form.size(), 0)) { err = L"发送 HTTP 请求失败"; return false; }
    if (!Receive(request.h, out.status, out.finalUrl, err)) return false;
    if (!ReadAll(request.h, out.body, 4 * 1024 * 1024, out.contentLength, nullptr, err)) return false;
    return true;
}

bool HttpPostJson(const std::wstring& url, const std::string& json, HttpResult& out, std::wstring& err) {
    out = HttpResult{};
    WinHttpHandle session, connect, request;
    // RPC 固定走本机直连，避免用户在“设置代理”里配置的代理把 127.0.0.1 也代理掉。
    if (!OpenSession(session, true)) { err = L"初始化 WinHTTP 失败"; return false; }
    if (!OpenRequest(session, connect, request, url, L"POST", err)) return false;
    std::vector<std::wstring> hdr = { L"Content-Type: application/json", L"Accept: application/json" };
    AddDefaultHeaders(request.h, hdr);
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (LPVOID)json.data(), (DWORD)json.size(), (DWORD)json.size(), 0)) { err = L"发送 HTTP 请求失败"; return false; }
    if (!Receive(request.h, out.status, out.finalUrl, err)) return false;
    if (!ReadAll(request.h, out.body, 4 * 1024 * 1024, out.contentLength, nullptr, err)) return false;
    return true;
}

bool HttpDownload(const std::wstring& url, const std::wstring& path, const std::vector<std::wstring>& headers, int64_t rangeStart, int64_t rangeEnd, ProgressFn progress, std::wstring& err, int* statusOut) {
    if (statusOut) *statusOut = 0;
    WinHttpHandle session, connect, request;
    if (!OpenSession(session)) { err = L"初始化 WinHTTP 失败"; return false; }
    if (!OpenRequest(session, connect, request, url, L"GET", err)) return false;
    AddDefaultHeaders(request.h, headers);
    if (rangeStart >= 0) {
        wchar_t rbuf[128];
        if (rangeEnd >= 0) swprintf_s(rbuf, L"Range: bytes=%lld-%lld", (long long)rangeStart, (long long)rangeEnd);
        else swprintf_s(rbuf, L"Range: bytes=%lld-", (long long)rangeStart);
        WinHttpAddRequestHeaders(request.h, rbuf, (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) { err = L"发送 HTTP 请求失败"; return false; }
    int status = 0; std::wstring finalUrl;
    if (!Receive(request.h, status, finalUrl, err)) return false;
    if (statusOut) *statusOut = status;
    if (status < 200 || status >= 400) { wchar_t b[64]; swprintf_s(b, L"HTTP 状态 %d", status); err = b; return false; }
    DWORD clen = 0; DWORD sz = sizeof(clen);
    int64_t total = -1;
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &clen, &sz, WINHTTP_NO_HEADER_INDEX))
        total = (int64_t)clen;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { err = L"创建下载文件失败"; return false; }
    int64_t received = 0;
    int64_t skip = (status == 200 && rangeStart > 0) ? rangeStart : 0;
    int64_t expected = (rangeStart >= 0 && rangeEnd >= 0) ? (rangeEnd - rangeStart + 1) : -1;
    bool ok = true;
    while (true) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.h, &avail)) { err = L"读取下载数据失败"; ok = false; break; }
        if (avail == 0) break;
        if (avail > 4 * 1024 * 1024) avail = 4 * 1024 * 1024;
        std::vector<uint8_t> buf(avail);
        DWORD rd = 0;
        if (!WinHttpReadData(request.h, buf.data(), avail, &rd)) { err = L"读取下载数据失败"; ok = false; break; }
        if (skip > 0) {
            if ((int64_t)rd <= skip) { skip -= rd; continue; }
            buf.erase(buf.begin(), buf.begin() + (size_t)skip);
            rd -= (DWORD)skip;
            skip = 0;
        }
        if (expected > 0 && received + (int64_t)rd > expected) {
            rd = (DWORD)(expected - received);
            if (rd == 0) break;
        }
        DWORD wr = 0;
        if (!WriteFile(f, buf.data(), rd, &wr, nullptr) || wr != rd) { err = L"写入下载文件失败"; ok = false; break; }
        received += rd;
        if (expected > 0 && received >= expected) break;
        if (progress && !progress(received, total)) { err = L"已取消"; ok = false; break; }
    }
    CloseHandle(f);
    if (!ok) { DeleteFileW(path.c_str()); return false; }
    return true;
}
