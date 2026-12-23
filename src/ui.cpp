#include "ui.h"
#include "http_client.h"
#include "m3u8.h"
#include "aria2_client.h"
#include "plugin_bridge.h"
#include "merge_dialog.h"
#include "extra_dialogs.h"
#include <commdlg.h>
#include <shlobj.h>
#include <powrprof.h>
#include <uxtheme.h>
#include <imm.h>
#include <sstream>
#include <iomanip>
#include <cstring>

#define MF_RADIOCHECK 0

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "imm32.lib")

static const wchar_t* kMainClass = L"M3U8RewriteMainWindow";
static const wchar_t* kInputClass = L"M3U8RewriteInputDialog";
static const wchar_t* kPluginClass = L"M3U8RewritePluginDialog";
static const wchar_t* kSlimScrollClass = L"M3U8RewriteSlimScroll";
static const wchar_t* kBarCoverClass = L"M3U8RewriteBarCover";
static int ShowVariantDialog(HWND parent, HFONT font, const std::wstring& name, const std::vector<M3U8Variant>& variants);
static const COLORREF kHeaderBg = RGB(242, 242, 242);
static const COLORREF kHeaderLine = RGB(212, 212, 212);
static const COLORREF kScrollTrack = RGB(240, 240, 240);
static const COLORREF kScrollThumb = RGB(205, 205, 205);
static const COLORREF kScrollThumbBorder = RGB(160, 160, 160);
struct SlimScrollData {
    HWND target = nullptr;
    bool dragging = false;
    int dragOffset = 0;
};
static const UINT WM_APP_HTTP_TASK = WM_APP + 1;
static const UINT WM_APP_TASK_DONE = WM_APP + 2;
static const UINT WM_APP_RESTORE_INPUT = WM_APP + 5;
static const UINT WM_APP_UPDATE_AVAILABLE = WM_APP + 6;

struct UpdateCheckResult {
    bool success = false;
    bool manual = false;
    std::wstring latestTag;
    std::wstring releaseUrl;
    std::wstring notes;   // Release 正文，摘要后显示在更新提示里
    std::wstring error;
};

struct UpdateThreadContext {
    HWND hwnd = nullptr;
    bool manual = false;
};
static const UINT_PTR TIMER_ID = 1;
static const UINT_PTR HOVER_TIMER_ID = 2;
// 列表右侧使用独立的原生滚动条控件：保留系统原生外观，同时把宽度压到 12px。
static const int BASE_W = 457;
static const int BASE_H = 517;
static const int TAB_Y = 66;
static const int LIST_Y = 90;
static const int LIST_H = 180;
static const int DETAIL_Y = 304;
static const int DETAIL_H = 192;

static std::wstring FindExistingTempDir(const std::wstring& outDir, const std::wstring& taskName, int taskId);

enum {
    IDM_BASIC_OPENOUT = 30501, IDM_BASIC_IMPORT, IDM_BASIC_MAXTASKS, IDM_BASIC_RETRIES, IDM_BASIC_TIMEOUT, IDM_BASIC_ARIA2,
    IDM_BASIC_SEGTHREADS,
    IDM_DL_HEADERS = 30001, IDM_DL_IGNORE, IDM_DL_VERIFY, IDM_DL_FORCE, IDM_DL_PROXY,
    IDM_DL_MANUAL, IDM_DL_PRE, IDM_DL_CONCAT_FORCE, IDM_DL_CONCAT_DISABLE, IDM_DL_CONCAT_NO_PRE,
    IDM_DL_MP4, IDM_DL_FLV, IDM_DL_TS, IDM_DL_RAW, IDM_DL_NONE, IDM_DL_KEEP, IDM_DL_SPEED,
    IDM_ADV_BACKUP, IDM_ADV_NONET, IDM_ADV_NOVALID, IDM_ADV_DEC_IGNORE, IDM_ADV_DEC_CBC,
    IDM_ADV_DEC_ECB, IDM_ADV_POST, IDM_ADV_POSTCFG, IDM_ADV_SHUTDOWN, IDM_ADV_SLEEP,
    IDM_OTHER_PLUGIN, IDM_OTHER_TOPMOST, IDM_OTHER_MERGE, IDM_OTHER_CHECKUPDATE,
    IDM_OTHER_UPDATELOG, IDM_OTHER_ABOUT, IDM_OTHER_SPONSOR,
    IDM_QUEUE_RESTART = 31001, IDM_QUEUE_OPEN, IDM_QUEUE_REQUEUE, IDM_QUEUE_DELETE, IDM_QUEUE_COPY, IDM_QUEUE_PAUSE,
    IDM_QUEUE_RENAME,
    IDM_FAIL_COPYINFO = 31101, IDM_FAIL_REQUEUE, IDM_FAIL_EXPORT_DETAIL, IDM_FAIL_EXPORT_CONFIG, IDM_FAIL_CLEAR
};

static int DpiScale(int v, int dpi) { return MulDiv(v, dpi, 96); }
static std::wstring ShowInputDialog(HWND parent, const wchar_t* title, const wchar_t* label, const std::wstring& initial, bool multiline, bool* okOut);
static std::wstring BaseNameForTask(const std::wstring& url) {
    std::wstring p = url;
    size_t q = p.find(L'?'); if (q != std::wstring::npos) p = p.substr(0, q);
    size_t slash = p.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? p : p.substr(slash + 1);
    if (name.empty()) name = L"m3u8_task";
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) name = name.substr(0, dot);
    return SanitizeFileName(name);
}
static std::wstring AppVersion() {
    return L"v0.0.43";
}
static std::wstring VersionString() {
    return AppVersion();
}

static std::wstring UpdateIgnorePath() {
    return JoinPath(GetExeDir(), L"update_ignore.txt");
}

static std::wstring ReadIgnoredUpdateTag() {
    std::wstring path = UpdateIgnorePath();
    if (!FileExists(path)) return L"";
    return TrimW(Utf8ToWide(ReadFileTextUtf8(path)));
}

static void SaveIgnoredUpdateTag(const std::wstring& tag) {
    if (tag.empty()) return;
    WriteFileTextUtf8(UpdateIgnorePath(), WideToUtf8(TrimW(tag) + L"\r\n"));
}

static std::wstring DisplayVersionTag(const std::wstring& tag) {
    std::wstring s = TrimW(tag);
    if (s.empty()) return s;
    if (s[0] == L'v' || s[0] == L'V') return s;
    return L"v" + s;
}

static int VersionPart(const std::wstring& s, int part) {
    size_t start = 0;
    for (int i = 0; i < part; ++i) {
        size_t dot = s.find(L'.', start);
        if (dot == std::wstring::npos) return 0;
        start = dot + 1;
    }
    size_t end = s.find(L'.', start);
    if (end == std::wstring::npos) end = s.size();
    int n = 0;
    for (size_t i = start; i < end; ++i) {
        if (s[i] < L'0' || s[i] > L'9') break;
        n = n * 10 + (s[i] - L'0');
    }
    return n;
}

// 返回 >0 表示 a 比 b 新，<0 表示更旧，0 表示相同。只比较数字段，忽略 v 前缀和预发布后缀。
static int CompareVersions(const std::wstring& a, const std::wstring& b) {
    std::wstring x = TrimW(a), y = TrimW(b);
    if (!x.empty() && (x[0] == L'v' || x[0] == L'V')) x.erase(0, 1);
    if (!y.empty() && (y[0] == L'v' || y[0] == L'V')) y.erase(0, 1);
    for (int i = 0; i < 4; ++i) {
        int pa = VersionPart(x, i);
        int pb = VersionPart(y, i);
        if (pa != pb) return pa > pb ? 1 : -1;
    }
    return 0;
}

static bool JsonExtractString(const std::string& body, const char* key, std::string& out) {
    std::string needle = "\"" + std::string(key) + "\"";
    size_t p = body.find(needle);
    if (p == std::string::npos) return false;
    p = body.find(':', p + needle.size());
    if (p == std::string::npos) return false;
    ++p;
    while (p < body.size() && (body[p] == ' ' || body[p] == '\t' || body[p] == '\r' || body[p] == '\n')) ++p;
    if (p >= body.size() || body[p] != '"') return false;
    ++p;
    std::string value;
    while (p < body.size()) {
        char c = body[p++];
        if (c == '"') {
            out = value;
            return true;
        }
        if (c == '\\' && p < body.size()) {
            char e = body[p++];
            switch (e) {
            case 'n': value += '\n'; break;
            case 'r': value += '\r'; break;
            case 't': value += '\t'; break;
            default: value += e; break;
            }
        } else {
            value += c;
        }
    }
    return false;
}

static void OpenReleasePage(HWND owner, const std::wstring& url) {
    HINSTANCE r = ShellExecuteW(owner, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) {
        MessageBoxW(owner, (L"无法打开下载页，请手动访问：\r\n" + url).c_str(), L"检查更新", MB_OK | MB_ICONWARNING);
    }
}

// 去掉行内的 Markdown 标记（加粗、代码、图片、链接），只留可读文字。
static std::wstring StripMarkdownInline(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        wchar_t c = s[i];
        if (c == L'*' || c == L'`' || c == L'~') { ++i; continue; }
        if (c == L'!' && i + 1 < s.size() && s[i + 1] == L'[') { ++i; continue; }
        if (c == L'[') {
            size_t close = s.find(L']', i + 1);
            if (close != std::wstring::npos) {
                std::wstring label = s.substr(i + 1, close - i - 1);
                size_t paren = close + 1;
                if (paren < s.size() && s[paren] == L'(') {
                    size_t rp = s.find(L')', paren);
                    if (rp != std::wstring::npos) { out += label; i = rp + 1; continue; }
                }
                out += label;
                i = close + 1;
                continue;
            }
        }
        out.push_back(c);
        ++i;
    }
    return TrimW(out);
}

// GitHub Release 正文是 Markdown 发版说明，更新提示里只保留开头几行要点，
// 去掉标题井号、列表符号和链接语法，避免整段说明撑满对话框。
static std::wstring SummarizeReleaseNotes(const std::wstring& body, size_t maxLines = 7, size_t maxChars = 300) {
    if (TrimW(body).empty()) return L"";
    std::wstring text = body;
    // 统一换行，并去掉可能出现的 HTML 注释。
    std::wstring norm;
    norm.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') {
            norm.push_back(L'\n');
            if (i + 1 < text.size() && text[i + 1] == L'\n') ++i;
        } else {
            norm.push_back(text[i]);
        }
    }
    for (;;) {
        size_t b = norm.find(L"<!--");
        if (b == std::wstring::npos) break;
        size_t e = norm.find(L"-->", b);
        if (e == std::wstring::npos) { norm.erase(b); break; }
        norm.erase(b, e - b + 3);
    }

    std::vector<std::wstring> linesOut;
    std::vector<bool> headingOut;
    bool truncated = false;
    size_t totalChars = 0;
    for (auto& raw : SplitW(norm, L'\n')) {
        std::wstring line = TrimW(raw);
        if (line.empty()) continue;
        if (line == L"---" || line == L"***" || line == L"___") continue;
        // Markdown 表格（产物/哈希表之类）在提示里没有意义，直接跳过。
        if (line[0] == L'|') continue;
        bool heading = false;
        if (line[0] == L'#') {
            size_t k = 0;
            while (k < line.size() && line[k] == L'#') ++k;
            // 一级标题就是版本标题，对话框里已经显示版本号，跳过。
            if (k == 1) continue;
            line = TrimW(line.substr(k));
            heading = true;
        } else if (line.rfind(L"- ", 0) == 0 || line.rfind(L"* ", 0) == 0 || line.rfind(L"+ ", 0) == 0) {
            line = L"· " + TrimW(line.substr(2));
        }
        line = StripMarkdownInline(line);
        if (line.empty()) continue;
        if (!linesOut.empty() && totalChars + 1 + line.size() > maxChars) { truncated = true; break; }
        totalChars += line.size() + (linesOut.empty() ? 0 : 1);
        linesOut.push_back(line);
        headingOut.push_back(heading);
        if (linesOut.size() >= maxLines) { truncated = true; break; }
    }
    // 结尾如果只剩一个小标题（后面的内容被截掉或本来就是空节），把它去掉，
    // 避免提示里出现孤零零的“产物”“验证结果”。
    while (!linesOut.empty() && headingOut.back()) {
        linesOut.pop_back();
        headingOut.pop_back();
    }
    std::wstring result;
    for (size_t i = 0; i < linesOut.size(); ++i) {
        if (i) result += L"\r\n";
        result += linesOut[i];
    }
    if (truncated && !result.empty()) result += L"\r\n…";
    return result;
}

static DWORD WINAPI UpdateCheckThreadProc(LPVOID param) {
    auto* ctx = (UpdateThreadContext*)param;
    HWND hwnd = ctx->hwnd;
    bool manual = ctx->manual;
    delete ctx;

    auto* result = new UpdateCheckResult();
    result->manual = manual;
    HttpResult response;
    std::wstring err;
    std::vector<std::wstring> headers = {
        L"User-Agent: M3U8-Rewrite",
        L"Accept: application/vnd.github+json"
    };
    bool ok = HttpGet(L"https://api.github.com/repos/CC-Hua/M3U8-Batch-downloader/releases/latest",
        headers, response, err, 2 * 1024 * 1024);
    if (!ok) {
        result->error = err.empty() ? L"网络请求失败" : err;
    } else if (response.status != 200) {
        result->error = L"HTTP " + std::to_wstring(response.status);
    } else {
        std::string tag, url, body;
        if (!JsonExtractString(response.body, "tag_name", tag) || tag.empty()) {
            result->error = L"返回内容缺少版本号";
        } else {
            result->latestTag = TrimW(Utf8ToWide(tag));
            if (!JsonExtractString(response.body, "html_url", url) || url.empty()) {
                result->releaseUrl = L"https://github.com/CC-Hua/M3U8-Batch-downloader/releases/latest";
            } else {
                result->releaseUrl = Utf8ToWide(url);
            }
            // 正文可选：老 Release 或接口未返回 body 时留空，提示里就不显示更新内容段。
            if (JsonExtractString(response.body, "body", body) && !body.empty()) {
                result->notes = SummarizeReleaseNotes(Utf8ToWide(body));
            }
            result->success = true;
        }
    }
    if (!PostMessageW(hwnd, WM_APP_UPDATE_AVAILABLE, 0, (LPARAM)result)) delete result;
    return 0;
}

static void PaintListHeader(HWND header, HDC dc) {
    RECT rc{}; GetClientRect(header, &rc);
    HBRUSH bg = CreateSolidBrush(kHeaderBg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(32, 42, 54));
    HFONT font = (HFONT)SendMessageW(header, WM_GETFONT, 0, 0);
    HFONT oldFont = font ? (HFONT)SelectObject(dc, font) : nullptr;
    int count = Header_GetItemCount(header);
    for (int i = 0; i < count; ++i) {
        RECT r{};
        if (!SendMessageW(header, HDM_GETITEMRECT, i, (LPARAM)&r)) continue;
        wchar_t text[256] = L"";
        HDITEMW item{};
        item.mask = HDI_TEXT;
        item.pszText = text;
        item.cchTextMax = 256;
        SendMessageW(header, HDM_GETITEMW, i, (LPARAM)&item);
        RECT tr = r;
        tr.left += 6;
        tr.right -= 3;
        DrawTextW(dc, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT line{ r.right - 1, r.top + 3, r.right, r.bottom - 3 };
        HBRUSH br = CreateSolidBrush(kHeaderLine);
        FillRect(dc, &line, br);
        DeleteObject(br);
    }
    RECT bottom{ 0, rc.bottom - 1, rc.right, rc.bottom };
    HBRUSH br = CreateSolidBrush(kHeaderLine);
    FillRect(dc, &bottom, br);
    DeleteObject(br);
    if (oldFont) SelectObject(dc, oldFont);
}

static LRESULT CALLBACK HeaderPaintProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        PaintListHeader(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINT:
    case WM_PRINTCLIENT: {
        HDC dc = (HDC)wp;
        if (dc) PaintListHeader(h, dc);
        return 0;
    }
    default:
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

// 盖住 ListView 自带的横向滚动条；分片列表只需要纵向滚动。
LRESULT CALLBACK MainWindow::BarCoverProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rc{}; GetClientRect(h, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        RECT top{ 0, 0, rc.right, 1 };
        HBRUSH line = CreateSolidBrush(kHeaderLine);
        FillRect(dc, &top, line);
        DeleteObject(line);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (HWND target = (HWND)GetWindowLongPtrW(h, GWLP_USERDATA)) {
            SendMessageW(target, WM_MOUSEWHEEL, wp, lp);
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static bool IsListScrollTarget(HWND h) {
    wchar_t cls[64] = L"";
    GetClassNameW(h, cls, 64);
    return wcscmp(cls, WC_LISTVIEWW) == 0;
}

static bool GetSlimRange(HWND target, SCROLLINFO& si) {    si = {};
    if (!target) return false;
    RECT rc{};
    GetClientRect(target, &rc);
    int clientH = rc.bottom - rc.top;
    if (clientH <= 0) return false;
    if (IsListScrollTarget(target)) {
        int count = ListView_GetItemCount(target);
        int rowH = 20;
        if (count > 0) {
            RECT ir{};
            if (ListView_GetItemRect(target, 0, &ir, LVIR_BOUNDS)) {
                rowH = ir.bottom - ir.top;
                if (rowH <= 0) rowH = 20;
            }
        }
        int page = clientH / rowH;
        if (page < 1) page = 1;
        si.nMin = 0;
        si.nMax = count > 0 ? count - 1 : 0;
        si.nPage = page;
        si.nPos = ListView_GetTopIndex(target);
    } else {
        int lines = (int)SendMessageW(target, EM_GETLINECOUNT, 0, 0);
        int lineH = 20;
        HDC dc = GetDC(target);
        if (dc) {
            HFONT font = (HFONT)SendMessageW(target, WM_GETFONT, 0, 0);
            HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
            TEXTMETRICW tm{};
            if (GetTextMetricsW(dc, &tm)) lineH = tm.tmHeight;
            if (old) SelectObject(dc, old);
            ReleaseDC(target, dc);
        }
        if (lineH < 1) lineH = 20;
        int page = clientH / lineH;
        if (page < 1) page = 1;
        si.nMin = 0;
        si.nMax = lines > 0 ? lines - 1 : 0;
        si.nPage = page;
        si.nPos = (int)SendMessageW(target, EM_GETFIRSTVISIBLELINE, 0, 0);
    }
    return true;
}

static bool GetSlimThumb(HWND h, HWND target, RECT& thumb) {
    RECT rc{}; GetClientRect(h, &rc);
    SCROLLINFO si{};
    if (!target || !GetSlimRange(target, si)) return false;
    int trackH = rc.bottom - rc.top;
    if (trackH <= 0) return false;
    int span = si.nMax - (int)si.nPage + 1;
    int thumbH = trackH;
    if (span > 0 && si.nPage > 0) {
        thumbH = (int)((double)si.nPage * trackH / ((double)si.nMax + 1.0));
        if (thumbH < 24) thumbH = 24;
        if (thumbH > trackH) thumbH = trackH;
    }
    int maxY = trackH - thumbH;
    int y = 0;
    if (span > 1 && maxY > 0) {
        int pos = si.nPos;
        if (pos < 0) pos = 0;
        if (pos > span - 1) pos = span - 1;
        y = (int)((double)pos * maxY / (double)(span - 1));
    }
    thumb = { rc.left + 1, rc.top + y, rc.right - 1, rc.top + y + thumbH };
    return true;
}

static void ScrollTargetTo(HWND target, int pos) {
    if (!target) return;
    SCROLLINFO si{};
    if (!GetSlimRange(target, si)) return;
    int maxPos = si.nMax - (int)si.nPage + 1;
    if (maxPos < 0) maxPos = 0;
    if (pos < 0) pos = 0;
    if (pos > maxPos) pos = maxPos;
    if (IsListScrollTarget(target)) {
        int top = ListView_GetTopIndex(target);
        int rowH = 20;
        RECT ir{};
        if (ListView_GetItemRect(target, 0, &ir, LVIR_BOUNDS)) {
            rowH = ir.bottom - ir.top;
            if (rowH <= 0) rowH = 20;
        }
        int delta = (pos - top) * rowH;
        if (delta) {
            SendMessageW(target, LVM_SCROLL, 0, delta);
            RedrawWindow(target, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
    } else {
        int delta = pos - si.nPos;
        if (delta) {
            SendMessageW(target, EM_LINESCROLL, 0, delta);
            RedrawWindow(target, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
    }
}

LRESULT CALLBACK MainWindow::SlimScrollProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    SlimScrollData* d = (SlimScrollData*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        d = new SlimScrollData();
        d->target = (HWND)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)d);
        return TRUE;
    }
    if (!d) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_NCDESTROY:
        delete d;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rc{}; GetClientRect(h, &rc);
        HBRUSH track = CreateSolidBrush(kScrollTrack);
        FillRect(dc, &rc, track);
        DeleteObject(track);
        RECT thumb{};
        if (GetSlimThumb(h, d->target, thumb)) {
            HBRUSH br = CreateSolidBrush(kScrollThumb);
            HPEN pen = CreatePen(PS_SOLID, 1, kScrollThumbBorder);
            HGDIOBJ ob = SelectObject(dc, br);
            HGDIOBJ op = SelectObject(dc, pen);
            RoundRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom, 5, 5);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(br);
            DeleteObject(pen);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT thumb{};
        bool hasThumb = GetSlimThumb(h, d->target, thumb);
        if (hasThumb && PtInRect(&thumb, pt)) {
            d->dragging = true;
            d->dragOffset = pt.y - thumb.top;
            SetCapture(h);
        } else {
            SCROLLINFO si{};
            if (GetSlimRange(d->target, si)) {
                int page = si.nPage > 0 ? (int)si.nPage : 1;
                ScrollTargetTo(d->target, si.nPos + (pt.y < thumb.top ? -page : page));
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!d->dragging) return 0;
        RECT rc{}; GetClientRect(h, &rc);
        RECT thumb{};
        if (!GetSlimThumb(h, d->target, thumb)) return 0;
        int trackH = rc.bottom - rc.top;
        int thumbH = thumb.bottom - thumb.top;
        int maxY = trackH - thumbH;
        int y = GET_Y_LPARAM(lp) - d->dragOffset;
        if (y < 0) y = 0;
        if (y > maxY) y = maxY;
        SCROLLINFO si{};
        if (GetSlimRange(d->target, si)) {
            int span = si.nMax - (int)si.nPage + 1;
            int pos = 0;
            if (maxY > 0 && span > 1) pos = (int)((double)y * (span - 1) / (double)maxY);
            ScrollTargetTo(d->target, pos);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (d->dragging) {
            d->dragging = false;
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        d->dragging = false;
        return 0;
    case WM_MOUSEWHEEL:
        if (d->target) SendMessageW(d->target, WM_MOUSEWHEEL, wp, lp);
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK MainWindow::ListHoverProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto self = (MainWindow*)ref;
    if (self) {
        if (msg == WM_MOUSEMOVE) {
            POINT screen{};
            GetCursorPos(&screen);
            POINT client = screen;
            ScreenToClient(h, &client);
            LVHITTESTINFO hti{};
            hti.pt = client;
            int item = ListView_HitTest(h, &hti);
            if (item >= 0) self->QueueTaskTip(h, item, screen);
            else self->HideTaskTip();
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
        } else if (msg == WM_MOUSELEAVE || msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MOUSEWHEEL) {
            self->HideTaskTip();
        }
    }
    return DefSubclassProc(h, msg, wp, lp);
}

void MainWindow::QueueTaskTip(HWND list, int item, const POINT& screenPt) {
    if (!hTaskTip_ || !list || item < 0) { HideTaskTip(); return; }
    // 同一行已经显示时不再重设文本/位置，避免鼠标每移动 1px 就触发 Tooltip 重排而狂闪。
    if (taskTipVisible_ && taskTipList_ == list && taskTipItem_ == item) {
        hoverPoint_ = screenPt;
        return;
    }
    // 换行时先隐藏旧浮层，等鼠标停稳 260ms 再显示新行，避免快速划线时逐行闪烁。
    if (hoverPending_ && hoverList_ == list && hoverItem_ == item) {
        hoverPoint_ = screenPt;
        return;
    }
    HideTaskTip();
    hoverPending_ = true;
    hoverList_ = list;
    hoverItem_ = item;
    hoverPoint_ = screenPt;
    SetTimer(hwnd_, HOVER_TIMER_ID, 260, nullptr);
}

void MainWindow::OnHoverTimer() {
    KillTimer(hwnd_, HOVER_TIMER_ID);
    if (!hoverPending_ || !hoverList_) return;
    HWND list = hoverList_;
    int item = hoverItem_;
    hoverPending_ = false;
    if (!IsWindow(list)) { HideTaskTip(); return; }
    POINT screen{};
    GetCursorPos(&screen);
    POINT client = screen;
    ScreenToClient(list, &client);
    LVHITTESTINFO hti{};
    hti.pt = client;
    if (ListView_HitTest(list, &hti) != item) { HideTaskTip(); return; }
    ShowTaskTip(list, item, screen);
}

void MainWindow::ShowTaskTip(HWND list, int item, const POINT& screenPt) {
    if (!hTaskTip_ || !list) return;
    auto& vec = (list == hQueue_) ? queue_ : failed_;
    if (item < 0 || item >= (int)vec.size()) { HideTaskTip(); return; }
    auto& t = vec[item];
    std::wstring taskName = t->Name();
    if (taskName.empty()) taskName = BaseNameForTask(t->Url());
    std::wstring tip = L"名称：" + taskName + L"\r\n链接：" + t->Url();
    std::wstring state = t->Message();
    if (t->State() == TaskState::Failed) {
        if (!state.empty()) tip += L"\r\n失败原因：" + state;
    } else if (!state.empty()) {
        tip += L"\r\n状态：" + state;
    }
    tip += L"\r\n进度：" + std::to_wstring(t->Progress()) + L"%";
    if (t->Total() > 0) tip += L"（" + std::to_wstring(t->Completed()) + L"/" + std::to_wstring(t->Total()) + L" 分片）";
    if (t->State() == TaskState::Done) {
        std::wstring out = t->FinalPath();
        if (!out.empty()) tip += L"\r\n输出：" + out;
    }
    if (taskTipVisible_ && taskTipList_ == list && taskTipItem_ == item && taskTipText_ == tip) return;

    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_TRACK;
    ti.hwnd = hwnd_;
    ti.uId = 1;
    ti.lpszText = const_cast<wchar_t*>(tip.c_str());
    SendMessageW(hTaskTip_, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
    if (!taskTipVisible_ || taskTipList_ != list || taskTipItem_ != item) {
        SendMessageW(hTaskTip_, TTM_TRACKPOSITION, 0, MAKELPARAM(screenPt.x + 16, screenPt.y + 20));
        SendMessageW(hTaskTip_, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti);
        taskTipVisible_ = true;
        taskTipList_ = list;
        taskTipItem_ = item;
    }
    taskTipText_ = tip;
}

void MainWindow::HideTaskTip() {
    if (hoverPending_) {
        KillTimer(hwnd_, HOVER_TIMER_ID);
        hoverPending_ = false;
        hoverList_ = nullptr;
        hoverItem_ = -1;
    }
    if (!hTaskTip_ || !taskTipVisible_) return;
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_TRACK;
    ti.hwnd = hwnd_;
    ti.uId = 1;
    SendMessageW(hTaskTip_, TTM_TRACKACTIVATE, FALSE, (LPARAM)&ti);
    taskTipVisible_ = false;
    taskTipList_ = nullptr;
    taskTipItem_ = -1;
    taskTipText_.clear();
}

MainWindow& MainWindow::Inst() {
    static MainWindow w;
    return w;
}

bool MainWindow::Create(HINSTANCE hInst) {
    inst_ = hInst;
    INITCOMMONCONTROLSEX icc{ sizeof(INITCOMMONCONTROLSEX), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    bgBrush_ = CreateSolidBrush(RGB(240, 240, 240));

    WNDCLASSEXW sc{};
    sc.cbSize = sizeof(sc);
    sc.lpfnWndProc = SlimScrollProc;
    sc.hInstance = inst_;
    sc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    sc.lpszClassName = kSlimScrollClass;
    if (!RegisterClassExW(&sc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    WNDCLASSEXW cover{};
    cover.cbSize = sizeof(cover);
    cover.lpfnWndProc = BarCoverProc;
    cover.hInstance = inst_;
    cover.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cover.lpszClassName = kBarCoverClass;
    if (!RegisterClassExW(&cover) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = inst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = bgBrush_;
    wc.lpszClassName = kMainClass;
    wc.hIcon = LoadIconW(inst_, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc)) return false;

    // 125% 及以下沿用 v0.0.36 的 96 DPI 初始界面，保持窗口和字号一致；
    // 150% 及以上按实际 DPI 放大，避免 200%/300% 下内容明显偏小。
    dpi_ = (int)GetLayoutDpiForWindowCompat(nullptr);

    RECT rc{ 0, 0, DpiScale(BASE_W, dpi_), DpiScale(BASE_H, dpi_) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME;
    DWORD exStyle = WS_EX_APPWINDOW;
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    hwnd_ = CreateWindowExW(exStyle, kMainClass, L"M3U8批量下载器_重制版_CCHua", style, x, y, w, h, nullptr, nullptr, inst_, this);
    if (!hwnd_) return false;

    // 多显示器下窗口实际所在显示器可能不是主屏；以窗口 DPI 为准。
    UINT actualDpi = GetLayoutDpiForWindowCompat(hwnd_);
    if (actualDpi && (int)actualDpi != dpi_) {
        dpi_ = (int)actualDpi;
        RECT clientRect{ 0, 0, DpiScale(BASE_W, dpi_), DpiScale(BASE_H, dpi_) };
        AdjustWindowRectEx(&clientRect, style, FALSE, exStyle);
        RECT current{};
        GetWindowRect(hwnd_, &current);
        SetWindowPos(hwnd_, nullptr, current.left, current.top,
            clientRect.right - clientRect.left, clientRect.bottom - clientRect.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
    }
    CreateControls();
    InitNativeMenu();
    Layout();
    ApplyFonts();

    Logger::Inst().Init(GetExeDir());
    EnsureDefaultFiles();
    LoadHeaderSettings(customHeaders_, keepHeaderContent_, headerPresets_);
    RebuildTaskOptions();
    Logger::Inst().Line(L"当前版本：" + VersionString());
    ParseStartupArgs();

    // 先显示主界面，再做 aria2/HTTP/插件初始化：用户感知启动更快。
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    // 启动时不自动恢复 bakup.txt：避免上次未完成的队列被静默带回。
    // 备份文件保留，程序退出时也不再清空，用户可主动导入。
    SetNetworkDetectEnabled(!noNetDetect_);
    RefreshStatus();
    RefreshQueue();

    Aria2Client::Inst().Start(GetExeDir());
    UpdateAria2Concurrency();
    http_.SetInfoProvider([this]() { return BuildInfoJson(); });
    http_.SetTaskHandler([this](HttpTask* t) {
        PostMessageW(hwnd_, WM_APP_HTTP_TASK, 0, (LPARAM)t);
    });
    http_.SetConfigHandler([this](bool v) {
        opts_.ignoreFailed = v;
        if (opts_.ignoreFailed) Logger::Inst().Line(L"HTTP 配置：分片忽略失败已启用");
    });
    http_.SetLogHandler([this](bool v) {
        Logger::Inst().SetFileEnabled(v);
        Logger::Inst().Line(L"HTTP 接口：日志文件写入" + std::wstring(v ? L"已开启" : L"已关闭"));
    });
    std::wstring err;
    int port = 0;
    if (http_.Start(hwnd_, port, err)) {
        httpStarted_ = true;
        httpPort_ = port;
        Logger::Inst().Line(L"HTTP接口初始化完成,端口：" + std::to_wstring(port));
    } else {
        Logger::Inst().Error(L"HTTP接口初始化失败：" + err);
    }
    Logger::Inst().Line(L"[更新提醒] 正在检查更新...");
    LoadPlugins();
    Logger::Inst().Line(L"插件加载完成");
    // 原版空闲时执行日志显示启动阶段信息；只有新任务开始后才清空并换成任务日志。
    {
        const std::wstring ts = L"[" + NowHHMM() + L"]";
        startupLog_ = ts + L"当前版本：" + VersionString() + L"\r\n"
            + ts + L"[更新提醒] 正在检查更新...\r\n"
            + ts + L"HTTP接口初始化完成,端口：" + std::to_wstring(httpStarted_ ? httpPort_ : port) + L"\r\n"
            + ts + L"插件加载完成";
        startupLogVisible_ = true;
    }
    RefreshTaskLog();
    RefreshStatus();
    RefreshQueue();
    UpdateSlimScrolls();
    SetTimer(hwnd_, TIMER_ID, 500, nullptr);
    StartUpdateCheck(false);
    return true;
}
int MainWindow::Run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

LRESULT CALLBACK MainWindow::WndProcStatic(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
    }
    auto self = (MainWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (self) return self->WndProc(h, msg, wp, lp);
    return DefWindowProcW(h, msg, wp, lp);
}
LRESULT CALLBACK MainWindow::EditTabProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = (MainWindow*)GetWindowLongPtrW(GetParent(h), GWLP_USERDATA);
    WNDPROC old = nullptr;
    if (self) old = (h == self->hUrl_) ? self->urlProc_ : self->nameProc_;
    if (self && msg == WM_KEYDOWN && wp == VK_TAB) {
        HWND target = (h == self->hUrl_) ? self->hName_ : self->hUrl_;
        if (target) {
            SetFocus(target);
            SendMessageW(target, EM_SETSEL, 0, -1);
        }
        return 0;
    }
    // TranslateMessage 仍会为 Tab 生成 WM_CHAR；编辑框默认处理会发系统提示音。
    if (self && msg == WM_CHAR && wp == VK_TAB) return 0;
    if (self && msg == WM_KILLFOCUS) {
        self->lastEditFocus_ = h;
        // 记录输入法状态和中英文/全半角模式；切回窗口时恢复，避免输入状态丢失。
        HIMC himc = ImmGetContext(h);
        if (himc) {
            DWORD conv = 0, sent = 0;
            BOOL open = ImmGetOpenStatus(himc);
            BOOL hasStatus = ImmGetConversionStatus(himc, &conv, &sent);
            if (h == self->hUrl_ && !self->urlImeSaved_) {
                if (hasStatus) { self->urlImeConv_ = conv; self->urlImeSent_ = sent; }
                self->urlImeOpen_ = open;
                self->urlImeSaved_ = TRUE;
            } else if (h == self->hName_ && !self->nameImeSaved_) {
                if (hasStatus) { self->nameImeConv_ = conv; self->nameImeSent_ = sent; }
                self->nameImeOpen_ = open;
                self->nameImeSaved_ = TRUE;
            }
            ImmReleaseContext(h, himc);
        }
        DWORD s = 0, e = 0;
        SendMessageW(h, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
        if (h == self->hUrl_) { self->urlSelStart_ = (int)s; self->urlSelEnd_ = (int)e; }
        else { self->nameSelStart_ = (int)s; self->nameSelEnd_ = (int)e; }
        LRESULT r = old ? CallWindowProcW(old, h, msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
        InvalidateRect(h, nullptr, FALSE);
        return r;
    }
    if (self && msg == WM_SETFOCUS) {
        self->lastEditFocus_ = h;
        LRESULT r = old ? CallWindowProcW(old, h, msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
        HIMC himc = ImmGetContext(h);
        if (himc) {
            if (h == self->hUrl_ && self->urlImeSaved_) {
                ImmSetOpenStatus(himc, self->urlImeOpen_);
                ImmSetConversionStatus(himc, self->urlImeConv_, self->urlImeSent_);
                self->urlImeSaved_ = FALSE;
            } else if (h == self->hName_ && self->nameImeSaved_) {
                ImmSetOpenStatus(himc, self->nameImeOpen_);
                ImmSetConversionStatus(himc, self->nameImeConv_, self->nameImeSent_);
                self->nameImeSaved_ = FALSE;
            }
            ImmReleaseContext(h, himc);
        }
        int s = (h == self->hUrl_) ? self->urlSelStart_ : self->nameSelStart_;
        int e = (h == self->hUrl_) ? self->urlSelEnd_ : self->nameSelEnd_;
        if (s >= 0 && e >= 0) SendMessageW(h, EM_SETSEL, (WPARAM)s, (LPARAM)e);
        return r;
    }
    if (old) return CallWindowProcW(old, h, msg, wp, lp);
    return DefWindowProcW(h, msg, wp, lp);
}

void MainWindow::CreateControls() {
    auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id) -> HWND {
        return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd_, (HMENU)(INT_PTR)id, inst_, nullptr);
    };
    mk(L"STATIC", L"文件/链:", SS_LEFT | SS_CENTERIMAGE, 1001);
    hUrl_ = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_NOHIDESEL, 1002);
    mk(L"STATIC", L"文件名", SS_LEFT | SS_CENTERIMAGE, 1003);
    hName_ = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_NOHIDESEL, 1004);
    hAdd_ = mk(L"BUTTON", L"添加", BS_PUSHBUTTON, 1005);
    urlProc_ = (WNDPROC)SetWindowLongPtrW(hUrl_, GWLP_WNDPROC, (LONG_PTR)EditTabProc);
    nameProc_ = (WNDPROC)SetWindowLongPtrW(hName_, GWLP_WNDPROC, (LONG_PTR)EditTabProc);

    hQueue_ = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_VSCROLL, 0, 0, 10, 10, hwnd_, (HMENU)1101, inst_, nullptr);
    hFailQueue_ = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_VSCROLL, 0, 0, 10, 10, hwnd_, (HMENU)1102, inst_, nullptr);
    ListView_SetExtendedListViewStyle(hQueue_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    ListView_SetExtendedListViewStyle(hFailQueue_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    for (HWND h : { hQueue_, hFailQueue_ }) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<wchar_t*>(L"任务链接"); col.cx = DpiScale(90, dpi_); ListView_InsertColumn(h, 0, &col);
        col.pszText = const_cast<wchar_t*>(L"任务名称"); col.cx = DpiScale(200, dpi_); ListView_InsertColumn(h, 1, &col);
        col.pszText = const_cast<wchar_t*>(L"状态"); col.cx = DpiScale(80, dpi_); ListView_InsertColumn(h, 2, &col);
    }
    {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT;
        col.pszText = const_cast<wchar_t*>(L"失败原因");
        ListView_SetColumn(hFailQueue_, 2, &col);
    }
    // 按钮从左到右：清空队列 / 全部暂停 / 全部开始，创建顺序与视觉顺序一致以保持 Tab 走位。
    hClear_ = mk(L"BUTTON", L"清空队列", BS_PUSHBUTTON, 1103);
    hPause_ = mk(L"BUTTON", L"全部暂停", BS_PUSHBUTTON, 1109);
    hStart_ = mk(L"BUTTON", L"全部开始", BS_PUSHBUTTON, 1104);
    hDetailGroup_ = mk(L"BUTTON", L"执行详情", BS_GROUPBOX, 1105);

    hFrag_ = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_VSCROLL, 0, 0, 10, 10, hwnd_, (HMENU)1106, inst_, nullptr);
    ListView_SetExtendedListViewStyle(hFrag_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<wchar_t*>(L"文件分片"); col.cx = DpiScale(100, dpi_); ListView_InsertColumn(hFrag_, 0, &col);
        col.pszText = const_cast<wchar_t*>(L"状态"); col.cx = DpiScale(60, dpi_); ListView_InsertColumn(hFrag_, 1, &col);
    }
    hLog_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL, 0, 0, 10, 10, hwnd_, (HMENU)1107, inst_, nullptr);
    hStatus_ = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 10, 10, hwnd_, (HMENU)1108, inst_, nullptr);
    SetWindowTextW(hStatus_, L"提示:可以直接拖入M3U8文件");

    // 任务列表悬浮详情：ListView 自带的 InfoTip 只在文字被截断时出现，
    // 这里用自管 Tooltip，鼠标停在任意任务行都能看到完整信息。
    hTaskTip_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, 10, 10, hwnd_, nullptr, inst_, nullptr);
    if (hTaskTip_) {
        SendMessageW(hTaskTip_, TTM_SETMAXTIPWIDTH, 0, 520);
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_TRACK;
        ti.hwnd = hwnd_;
        ti.uId = 1;
        ti.lpszText = const_cast<wchar_t*>(L"");
        SendMessageW(hTaskTip_, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
    SetWindowSubclass(hQueue_, ListHoverProc, 10, (DWORD_PTR)this);
    SetWindowSubclass(hFailQueue_, ListHoverProc, 11, (DWORD_PTR)this);

    // 不再创建列表外侧的独立滚动条，队列/失败/分片/日志直接使用 ListView/Edit
    // 自带的原生纵向滚动条，滚动条位于列表内部，并常驻显示、不自动隐藏。

    for (HWND list : { hQueue_, hFailQueue_, hFrag_ }) {
        HWND header = ListView_GetHeader(list);
        if (header) SetWindowSubclass(header, HeaderPaintProc, 1, (DWORD_PTR)list);
    }
    HideNativeScrollbars();
    DragAcceptFiles(hwnd_, TRUE);
}
void MainWindow::Layout() {
    if (!hwnd_ || IsIconic(hwnd_)) return;
    RECT rc{}; GetClientRect(hwnd_, &rc);
    int cw = rc.right, ch = rc.bottom;
    if (cw <= 0 || ch <= 0) return;
    int d = dpi_;
    int lw = MulDiv(cw, 96, d);
    int lh = MulDiv(ch, 96, d);
    auto M = [&](HWND h, int x, int y, int w, int hgt) { MoveWindow(h, DpiScale(x, d), DpiScale(y, d), DpiScale(w, d), DpiScale(hgt, d), TRUE); };
    auto label1 = GetDlgItem(hwnd_, 1001);
    auto label2 = GetDlgItem(hwnd_, 1003);
    int addX = lw - 75;
    int editW = std::max(80, addX - 78);
    M(label1, 8, 1, 64, 24);
    M(hUrl_, 74, 0, editW, 28);
    M(label2, 8, 32, 64, 24);
    M(hName_, 74, 30, editW, 28);
    M(hAdd_, addX, 0, 64, 58);

    int detailTop = lh - 213;
    if (detailTop < 278) detailTop = 278;
    int buttonsY = detailTop - 36;
    int queueH = std::max(60, buttonsY - LIST_Y - 4);
    int listW = lw - 16;
    M(hQueue_, 8, LIST_Y, listW, queueH);
    M(hFailQueue_, 8, LIST_Y, listW, queueH);
    // 队列/失败队列的纵向滚动条常驻显示，不随内容多少自动隐藏；
    // 原生纵向条占用非客户区，不覆盖列表内容。
    for (HWND h : { hQueue_, hFailQueue_ }) {
        if (h) ShowScrollBar(h, SB_VERT, TRUE);
    }
    RECT qr{}; GetClientRect(hQueue_, &qr);
    int queueLinkW = DpiScale(90, d);
    int queueStatusW = DpiScale(60, d);
    int queueNameW = std::max(DpiScale(150, d), (int)qr.right - queueLinkW - queueStatusW - 2);
    // 失败队列第 3 列是“失败原因”：按表头文字实测宽度 + 表头左右内边距（见 PaintListHeader
    // 的 6px/3px）收紧到刚好放得下，不留空白；单元格里的长文本按默认省略显示，完整内容看悬停提示。
    int failReasonW = DpiScale(88, d);
    if (font_) {
        HDC dc = GetDC(hwnd_);
        if (dc) {
            HFONT oldFont = (HFONT)SelectObject(dc, font_);
            SIZE sz{};
            if (GetTextExtentPoint32W(dc, L"失败原因", 4, &sz) && sz.cx > 0) {
                failReasonW = (int)sz.cx + 6 + 3 + 2;
            }
            SelectObject(dc, oldFont);
            ReleaseDC(hwnd_, dc);
        }
    }
    int failNameW = (int)qr.right - queueLinkW - failReasonW - 2;
    if (failNameW < DpiScale(110, d)) {
        failNameW = DpiScale(110, d);
        failReasonW = std::max(DpiScale(96, d), (int)qr.right - queueLinkW - failNameW - 2);
    }
    ListView_SetColumnWidth(hQueue_, 0, queueLinkW);
    ListView_SetColumnWidth(hQueue_, 1, queueNameW);
    ListView_SetColumnWidth(hQueue_, 2, queueStatusW);
    ListView_SetColumnWidth(hFailQueue_, 0, queueLinkW);
    ListView_SetColumnWidth(hFailQueue_, 1, failNameW);
    ListView_SetColumnWidth(hFailQueue_, 2, failReasonW);

    int btnRight = lw - 7;
    int clearW = 68, startW = 76, pauseW = 76, gap = 6;
    int buttonH = 28;
    int xStart = btnRight - startW;
    int xPause = xStart - gap - pauseW;
    int xClear = xPause - gap - clearW;
    M(hClear_, xClear, buttonsY, clearW, buttonH);
    M(hPause_, xPause, buttonsY, pauseW, buttonH);
    M(hStart_, xStart, buttonsY, startW, buttonH);

    int detailH = lh - detailTop - 32;
    if (detailH < 150) detailH = 150;
    int groupTop = detailTop - 4;
    int groupH = detailH + 4;
    M(hDetailGroup_, 4, groupTop, lw - 8, groupH);
    int innerH = groupH - 23;
    int fragW = (lw - 16) * 46 / 100;
    if (fragW < 204) fragW = 204;
    if (fragW > 300) fragW = 300;
    int maxFrag = lw - 8 - 8 - 100;
    if (maxFrag > 100 && fragW > maxFrag) fragW = maxFrag;
    // 分片窗口按最长“分片名/状态”自适应宽度；没有分片时保持默认比例。
    if (!detailSegments_.empty() && fontFrag_) {
        HDC dc = GetDC(hwnd_);
        if (dc) {
            HFONT oldFont = (HFONT)SelectObject(dc, fontFrag_);
            auto textLogicalW = [&](const std::wstring& text) -> int {
                SIZE sz{};
                if (!GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &sz)) return 0;
                return MulDiv((int)sz.cx, 96, d);
            };
            int maxName = 0, maxStatus = 0;
            for (auto& s : detailSegments_) {
                int w = textLogicalW(s.name);
                if (w > maxName) maxName = w;
                w = textLogicalW(s.status == L"等待" || s.status == L"下载中" || s.status == L"完成" || (s.status == L"失败" && s.progress > 0) ? s.pct : s.status);
                if (w > maxStatus) maxStatus = w;
            }
            int preferred = maxName + maxStatus + 40;
            if (preferred < 204) preferred = 204;
            if (preferred > maxFrag) preferred = maxFrag;
            fragW = preferred;
            SelectObject(dc, oldFont);
            ReleaseDC(hwnd_, dc);
        }
    }
    int logX = 8 + fragW + 8;
    int logW = std::max(80, lw - logX - 8);
    M(hFrag_, 8, detailTop + 18, fragW, innerH);
    M(hLog_, logX, detailTop + 18, logW, innerH);
    for (HWND h : { hFrag_, hLog_ }) {
        if (h) ShowScrollBar(h, SB_VERT, TRUE);
    }
    RECT fr{}; GetClientRect(hFrag_, &fr);
    int fragStatusW = std::max(DpiScale(55, d), (int)fr.right - DpiScale(100, d) - 2);
    if (fragStatusW > (int)fr.right - DpiScale(60, d)) fragStatusW = std::max(DpiScale(45, d), (int)fr.right - DpiScale(60, d));
    ListView_SetColumnWidth(hFrag_, 1, fragStatusW);
    ListView_SetColumnWidth(hFrag_, 0, std::max(DpiScale(80, d), (int)fr.right - fragStatusW - 2));
    HideNativeScrollbars();
    UpdateSlimScrolls();
    if (hStatus_) {
        SendMessageW(hStatus_, WM_SIZE, 0, 0);
        int verW = DpiScale(90, d);
        int speedW = DpiScale(150, d);
        int parts[3] = { cw - verW - speedW, cw - verW, -1 };
        SendMessageW(hStatus_, SB_SETPARTS, 3, (LPARAM)parts);
        RefreshStatus();
    }
}
void MainWindow::HideNativeScrollbars() {
    // 只隐藏横向条；纵向条改用 ListView/Edit 自带的内部滚动条，
    // 由控件常驻显示，不再用列表外侧的独立滚动条。
    for (HWND h : { hQueue_, hFailQueue_, hFrag_, hLog_ }) {
        if (h) ShowScrollBar(h, SB_HORZ, FALSE);
    }
}

void MainWindow::UpdateSlimScrolls() {
    // 原生纵向滚动条保留在列表上但隐藏，右侧改用独立的原生 SCROLLBAR 控件，
    // 这样既有系统原生外观，又能把宽度压到 12px。
    HideNativeScrollbars();
    for (HWND h : { hQueue_, hFailQueue_, hFrag_, hLog_ }) {
        if (h) ShowScrollBar(h, SB_VERT, TRUE);
    }
    for (HWND h : { hQueue_, hFailQueue_, hFrag_ }) {
        if (h) ShowScrollBar(h, SB_HORZ, FALSE);
    }
    if (hFragBarCover_) ShowWindow(hFragBarCover_, SW_HIDE);
    struct Entry { HWND bar; HWND target; };
    Entry entries[] = {
        { hQueueScroll_, hQueue_ }, { hFailScroll_, hFailQueue_ },
        { hFragScroll_, hFrag_ }, { hLogScroll_, hLog_ }
    };
    for (auto& e : entries) {
        if (!e.bar || !e.target) continue;
        SCROLLINFO si{};
        if (!GetSlimRange(e.target, si)) {
            ShowWindow(e.bar, SW_HIDE);
            continue;
        }
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        SetScrollInfo(e.bar, SB_CTL, &si, TRUE);
        bool need = (si.nMax - (int)si.nPage + 1) > 0;
        ShowWindow(e.bar, need ? SW_SHOW : SW_HIDE);
        if (need) InvalidateRect(e.bar, nullptr, FALSE);
    }
}

void MainWindow::OnScrollBar(HWND bar, int code, int pos) {
    HWND target = nullptr;
    if (bar == hQueueScroll_) target = hQueue_;
    else if (bar == hFailScroll_) target = hFailQueue_;
    else if (bar == hFragScroll_) target = hFrag_;
    else if (bar == hLogScroll_) target = hLog_;
    if (!target) return;

    SCROLLINFO si{};
    if (!GetSlimRange(target, si)) return;
    int maxPos = si.nMax - (int)si.nPage + 1;
    if (maxPos < 0) maxPos = 0;
    int page = si.nPage > 0 ? (int)si.nPage : 1;
    int cur = si.nPos;
    switch (code) {
    case SB_LINEUP: cur -= 1; break;
    case SB_LINEDOWN: cur += 1; break;
    case SB_PAGEUP: cur -= page; break;
    case SB_PAGEDOWN: cur += page; break;
    case SB_TOP: cur = 0; break;
    case SB_BOTTOM: cur = maxPos; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: cur = pos; break;
    case SB_ENDSCROLL: cur = si.nPos; break;
    default: return;
    }
    if (cur < 0) cur = 0;
    if (cur > maxPos) cur = maxPos;
    ScrollTargetTo(target, cur);
    UpdateSlimScrolls();
}

void MainWindow::ApplyFonts() {
    HFONT oldFont = font_;
    HFONT oldBold = fontBold_;
    HFONT oldSmall = fontSmall_;
    HFONT oldFrag = fontFrag_;
    HFONT oldGroup = fontGroup_;

    int h = -MulDiv(11, dpi_, 72);
    HFONT newFont = CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    HFONT newBold = CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    HFONT newSmall = CreateFontW(-MulDiv(10, dpi_, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    HFONT newFrag = CreateFontW(-MulDiv(10, dpi_, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    HFONT newGroup = CreateFontW(-MulDiv(13, dpi_, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (newFont) font_ = newFont;
    if (newBold) fontBold_ = newBold;
    if (newSmall) fontSmall_ = newSmall;
    if (newFrag) fontFrag_ = newFrag;
    if (newGroup) fontGroup_ = newGroup;

    EnumChildWindows(hwnd_, [](HWND h, LPARAM lp) -> BOOL {
        SendMessageW(h, WM_SETFONT, (WPARAM)lp, TRUE);
        return TRUE;
    }, (LPARAM)font_);
    for (HWND h : { hQueue_, hFailQueue_, hFrag_ }) {
        SendMessageW(h, WM_SETFONT, (WPARAM)font_, TRUE);
    }
    // 分片列表用 10pt，信息更紧凑；任务队列与日志保持 11pt。
    SendMessageW(hFrag_, WM_SETFONT, (WPARAM)fontFrag_, TRUE);
    // “执行详情”分组标题单独放大，其他控件不变。
    if (hDetailGroup_) SendMessageW(hDetailGroup_, WM_SETFONT, (WPARAM)fontGroup_, TRUE);
    for (HWND list : { hQueue_, hFailQueue_, hFrag_ }) {
        HWND header = ListView_GetHeader(list);
        if (header) InvalidateRect(header, nullptr, TRUE);
    }
    if (hwnd_) DrawMenuBar(hwnd_);

    if (oldFont && oldFont != font_) DeleteObject(oldFont);
    if (oldBold && oldBold != fontBold_) DeleteObject(oldBold);
    if (oldSmall && oldSmall != fontSmall_) DeleteObject(oldSmall);
    if (oldFrag && oldFrag != fontFrag_) DeleteObject(oldFrag);
    if (oldGroup && oldGroup != fontGroup_) DeleteObject(oldGroup);
}
void MainWindow::InitMenus() {}

void MainWindow::AppendLog(const std::wstring& line) {
    if (!hLog_) return;
    std::wstring text = line;
    int len = GetWindowTextLengthW(hLog_);
    if (len > 120000) {
        std::wstring old = GetWindowTextStr(hLog_);
        old = old.substr(old.size() > 30000 ? old.size() - 30000 : 0);
        SetWindowTextW(hLog_, old.c_str());
        len = GetWindowTextLengthW(hLog_);
    }
    SendMessageW(hLog_, EM_SETSEL, len, len);
    std::wstring add = text + L"\r\n";
    SendMessageW(hLog_, EM_REPLACESEL, FALSE, (LPARAM)add.c_str());
    SendMessageW(hLog_, EM_SCROLLCARET, 0, 0);
    UpdateSlimScrolls();
}
void MainWindow::PollPluginEvents() {
    std::vector<PluginEvent> events;
    if (!PluginBridge::Inst().PollEvents(events)) return;
    for (auto& e : events) {
        if (e.type == 0) {
            std::wstring line = L"[插件] " + e.text;
            if (e.level >= 2) Logger::Inst().Error(line);
            else Logger::Inst().Line(line);
        } else if (e.type == 1 && !e.url.empty()) {
            AddTask(e.name.empty() ? e.url : e.name, e.url, opts_, true);
        }
    }
}

void MainWindow::OnTimer() {
    if (updating_ || closing_) return;
    // 全局日志不再混入“执行日志”；执行日志只显示当前活动任务的日志。
    Logger::Inst().Drain();
    PollPluginEvents();
    // 主任务解析到 #EXT-X-MEDIA 后，按原版行为追加一个 <name>_audio 子任务。
    // 子任务先保持等待，待主任务结束再启动，避免与主任务争抢进度显示。
    struct PendingAudioAdd {
        std::shared_ptr<DownloadTask> parent;
        std::wstring name;
        std::wstring url;
    };
    std::vector<PendingAudioAdd> pendingAudio;
    for (auto& t : queue_) {
        std::wstring name, url;
        if (t->TakePendingAudio(name, url)) pendingAudio.push_back({ t, name, url });
    }
    for (auto& p : pendingAudio) {
        auto child = std::make_shared<DownloadTask>(nextId_++, p.name, p.url, p.parent->Options());
        AttachTaskCallback(child);
        child->SetParentId(p.parent->Id());
        child->SetAutoStart(false);
        auto it = std::find(queue_.begin(), queue_.end(), p.parent);
        if (it == queue_.end()) queue_.push_back(child);
        else queue_.insert(it + 1, child);
        SaveBackup();
    }
    for (size_t i = 0; i < queue_.size();) {
        auto t = queue_[i];
        t->JoinIfFinished();
        if (t->State() == TaskState::Done) {
            if (selected_ == t) { retainLog_ = true; selected_.reset(); }
            int parentId = t->Id();
            queue_.erase(queue_.begin() + i);
            // 主任务结束后放行它的独立音轨子任务。
            for (auto& q : queue_) if (q->ParentId() == parentId) q->SetAutoStart(true);
            SaveBackup();
            continue;
        }
        if (t->State() == TaskState::Failed) {
            // 任务消息本身以“失败：”开头，日志前缀已写“任务失败：”，去掉重复前缀。
            std::wstring failMsg = t->Message();
            const std::wstring failPrefix = L"失败：";
            if (failMsg.rfind(failPrefix, 0) == 0) failMsg = failMsg.substr(failPrefix.size());
            Logger::Inst().Line(L"任务失败：" + failMsg);
            if (selected_ == t) { retainLog_ = true; selected_.reset(); }
            int parentId = t->Id();
            failed_.push_back(t);
            queue_.erase(queue_.begin() + i);
            for (auto& q : queue_) if (q->ParentId() == parentId) q->SetAutoStart(true);
            SaveBackup();
            continue;
        }
        ++i;
    }
    // 统一由 PumpTasks 启动等待任务：StartAll 会标记整个队列，
    // 每完成一个任务都在这里补上下一个，直到队列清空。
    PumpTasks();
    RefreshQueue();
    RefreshDetail();
    RefreshStatus();
    for (size_t i = 0; i < retired_.size();) {
        if (retired_[i]->JoinFor(0)) retired_.erase(retired_.begin() + i);
        else ++i;
    }
    for (size_t i = 0; i < pendingCleanup_.size();) {
        if (DeleteDirRecursive(pendingCleanup_[i])) pendingCleanup_.erase(pendingCleanup_.begin() + i);
        else ++i;
    }
    UpdateSlimScrolls();
    if (postAllArmed_ && !postAllTriggered_ && queue_.empty()) {
        postAllTriggered_ = true;
        postAllArmed_ = false;
        if (opts_.postEnabled && opts_.postOnlyAfterAll && !opts_.postCommand.empty()) {
            std::wstring outDir = outputDir_.empty() ? JoinPath(GetExeDir(), L"output") : outputDir_;
            EnsureDir(outDir);
            std::wstring cmd = ExpandPostCommand(opts_.postCommand, GetExeDir(), outDir, L"", L"", L"", L"");
            DWORD code = 1;
            std::wstring err;
            Logger::Inst().Line(L"全部任务结束，执行后置处理");
            if (RunProcessHidden(cmd, outDir, code, err)) Logger::Inst().Line(L"后置处理退出码 " + std::to_wstring(code));
            else Logger::Inst().Line(L"后置处理失败：" + err);
        }
    }
    if (shutdownWhenDone_ && shutdownArmed_ && !shutdownTriggered_ && queue_.empty() && failed_.empty()) {
        shutdownTriggered_ = true;
        shutdownArmed_ = false;
        Logger::Inst().Line(L"全部任务已完成，开始关机倒计时");
        ShutdownGate::Inst().Arm(shutdownSeconds_);
    } else if (queue_.empty() && failed_.empty()) {
        shutdownArmed_ = false;
    }
    if (sleepWhenDone_ && sleepArmed_ && !sleepTriggered_ && queue_.empty() && failed_.empty()
        && !(shutdownWhenDone_ && shutdownTriggered_)) {
        sleepTriggered_ = true;
        Logger::Inst().Line(L"所有任务已完成，系统即将进入睡眠");
        SetSuspendState(FALSE, TRUE, FALSE);
    } else if (queue_.empty() && failed_.empty()) {
        sleepArmed_ = false;
    }
}

void MainWindow::RefreshStatus() {
    if (!hStatus_) return;
    std::wstring left = L"提示:可以直接拖入M3U8文件";
    std::wstring ver = AppVersion();
    std::wstring speed = L"速度 0 KB/s";
    ULONGLONG totalBytes = 0;
    bool downloading = false;
    for (auto& t : queue_) {
        TaskState st = t->State();
        if (st == TaskState::Downloading || st == TaskState::Parsing) {
            downloading = true;
            totalBytes += t->NetworkBytes();
        }
    }
    ULONGLONG now = GetTickCount64();
    if (downloading) {
        // 用真实网络字节做约 1 秒滑动窗口；aria2 的 completedLength 不受预分配影响。
        if (!speedSamples_.empty() && totalBytes < speedSamples_.back().bytes) speedSamples_.clear();
        speedSamples_.push_back({ now, totalBytes });
        while (speedSamples_.size() > 2 && now - speedSamples_.front().tick > 1500) speedSamples_.pop_front();
        ULONGLONG span = now - speedSamples_.front().tick;
        if (speedSamples_.size() >= 2 && span >= 500) {
            ULONGLONG delta = totalBytes >= speedSamples_.front().bytes ? totalBytes - speedSamples_.front().bytes : 0;
            double bps = (double)delta * 1000.0 / (double)span;
            speed = L"速度 " + FormatBytes((int64_t)(bps + 0.5)) + L"/s";
        } else if (!lastStatusSpeed_.empty()) {
            speed = lastStatusSpeed_;
        }
    } else {
        speedSamples_.clear();
    }
    // 状态栏每 500ms 被 OnTimer 刷新一次，只在文字真正变化时重绘，避免闪烁。
    if (left != lastStatusLeft_) {
        SendMessageW(hStatus_, SB_SETTEXTW, 0, (LPARAM)left.c_str());
        lastStatusLeft_ = left;
    }
    if (speed != lastStatusSpeed_) {
        SendMessageW(hStatus_, SB_SETTEXTW, 1, (LPARAM)speed.c_str());
        lastStatusSpeed_ = speed;
    }
    if (ver != lastStatusVer_) {
        SendMessageW(hStatus_, SB_SETTEXTW, 2, (LPARAM)ver.c_str());
        lastStatusVer_ = ver;
    }
    if (hPause_) {
        // 主界面按钮固定为“全部暂停”，单任务暂停/继续放在任务列表右键菜单。
        bool can = !queue_.empty();
        bool enabled = IsWindowEnabled(hPause_) != FALSE;
        if (enabled != can) EnableWindow(hPause_, can ? TRUE : FALSE);
        wchar_t current[32] = L"";
        GetWindowTextW(hPause_, current, 32);
        if (std::wstring(L"全部暂停") != current) SetWindowTextW(hPause_, L"全部暂停");
    }
}
static bool SameListText(HWND list, int item, int sub, const std::wstring& text) {
    wchar_t buf[512] = L"";
    ListView_GetItemText(list, item, sub, buf, 512);
    return text == buf;
}
static bool IsFolderTaskUrl(const std::wstring& url) {
    return url.rfind(L"folder:", 0) == 0;
}
static std::wstring FolderTaskPath(const std::wstring& url) {
    return IsFolderTaskUrl(url) ? url.substr(7) : L"";
}
static std::wstring DisplayTaskUrl(const std::wstring& url) {
    if (IsFolderTaskUrl(url)) return L"[下载目录] " + FolderTaskPath(url);
    return url;
}
static void RestoreListTopIndex(HWND list, int top) {
    if (!list || top <= 0) return;
    int current = ListView_GetTopIndex(list);
    if (current < 0 || current == top) return;
    int rowH = 20;
    RECT r{};
    if (ListView_GetItemRect(list, 0, &r, LVIR_BOUNDS)) {
        int h = r.bottom - r.top;
        if (h > 0) rowH = h;
    }
    SendMessageW(list, LVM_SCROLL, 0, (top - current) * rowH);
}

void MainWindow::RefreshQueue() {
    if (updating_) return;
    updating_ = true;
    int selId = selected_ ? selected_->Id() : -1;
    HWND list = activeTab_ == 0 ? hQueue_ : hFailQueue_;
    auto& vec = activeTab_ == 0 ? queue_ : failed_;
    // 重建 ListView 会清掉滚动位置和行选中状态。先记下旧位置，重建后恢复，
    // 避免删除/完成任务时列表自动跳回顶部。
    const int oldTop = ListView_GetTopIndex(list);
    const int oldSelRow = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    const int oldListSelId = (oldSelRow >= 0 && oldSelRow < (int)vec.size()) ? vec[oldSelRow]->Id() : -1;
    int count = ListView_GetItemCount(list);
    bool rebuild = (count != (int)vec.size());
    if (!rebuild) {
        for (size_t i = 0; i < vec.size(); ++i) {
            if (!SameListText(list, (int)i, 0, DisplayTaskUrl(vec[i]->Url()))) { rebuild = true; break; }
        }
    }
    int selectionRow = -1;
    if (rebuild) {
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list);
        for (size_t i = 0; i < vec.size(); ++i) {
            auto& t = vec[i];
            std::wstring status = t->Message();
            LVITEMW it{};
            it.mask = LVIF_TEXT;
            it.iItem = (int)i;
            std::wstring url = DisplayTaskUrl(t->Url());
            std::wstring name = t->Name();
            it.pszText = const_cast<wchar_t*>(url.c_str());
            ListView_InsertItem(list, &it);
            ListView_SetItemText(list, (int)i, 1, const_cast<wchar_t*>(name.c_str()));
            ListView_SetItemText(list, (int)i, 2, const_cast<wchar_t*>(status.c_str()));
        }
        if (selId >= 0) {
            for (size_t i = 0; i < vec.size(); ++i) if (vec[i]->Id() == selId) {
                selectionRow = (int)i;
                ListView_SetItemState(list, (int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                break;
            }
        }
        // 删除当前选中任务后，选中原位置的下一条；删的是最后一条则选中新的最后一条。
        if (selectionRow < 0 && !vec.empty()) {
            int row = oldSelRow;
            if (row < 0) row = 0;
            if (row >= (int)vec.size()) row = (int)vec.size() - 1;
            selected_ = vec[row];
            selectionRow = row;
            ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
        // 恢复滚动位置；只有“新增任务成为当前选中项”时才把它滚进视野。
        // 删除/完成任务时 selected_ 已重置，必须最后再恢复一次 top，
        // 避免 ListView_SetItemState 把列表带回顶部。
        int top = oldTop;
        if (top < 0) top = 0;
        if (!vec.empty() && top >= (int)vec.size()) top = (int)vec.size() - 1;
        bool ensureNewSelection = (selId >= 0 && selectionRow >= 0 && vec[selectionRow]->Id() == selId &&
                                   selId != oldListSelId);
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        // 必须在恢复重绘后滚动；WM_SETREDRAW=FALSE 期间 LVM_SCROLL /
        // ListView_EnsureVisible 不会更新 ListView 的 top index，
        // 删除任务时会跳回顶部，新增任务也可能不在视野内。
        if (ensureNewSelection) {
            ListView_EnsureVisible(list, selectionRow, FALSE);
        } else if (!vec.empty()) {
            RestoreListTopIndex(list, top);
        }
        InvalidateRect(list, nullptr, FALSE);
        RECT cr{}; GetClientRect(hwnd_, &cr);
        RECT topRect{ 0, 0, cr.right, DpiScale(LIST_Y, dpi_) };
        InvalidateRect(hwnd_, &topRect, FALSE);
    } else {
        for (size_t i = 0; i < vec.size(); ++i) {
            auto& t = vec[i];
            std::wstring status = t->Message();
            if (!SameListText(list, (int)i, 1, t->Name())) ListView_SetItemText(list, (int)i, 1, const_cast<wchar_t*>(t->Name().c_str()));
            if (!SameListText(list, (int)i, 2, status)) ListView_SetItemText(list, (int)i, 2, const_cast<wchar_t*>(status.c_str()));
        }
    }
    // 页签标题里的数量由两个列表共同决定：停留在“失败队列”时“当前队列(N)”里的 N 变化，
    // 或反过来，都要重绘页签区域，不能只在当前列表重建时刷新。
    {
        std::wstring tabSig = std::to_wstring(queue_.size()) + L"/" + std::to_wstring(failed_.size());
        if (tabSig != tabSig_) {
            tabSig_ = tabSig;
            RECT cr{};
            GetClientRect(hwnd_, &cr);
            RECT tabRect{ 0, DpiScale(TAB_Y, dpi_), cr.right, DpiScale(LIST_Y, dpi_) };
            InvalidateRect(hwnd_, &tabRect, FALSE);
        }
    }
    if (vec.empty()) {
        selected_.reset();
    } else {
        bool found = false;
        if (selected_) {
            for (auto& t : vec) if (t->Id() == selected_->Id()) { found = true; break; }
        }
        if (!found) {
            int row = oldSelRow;
            if (row < 0) row = 0;
            if (row >= (int)vec.size()) row = (int)vec.size() - 1;
            selected_ = vec[row];
            ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            if (oldTop >= 0) RestoreListTopIndex(list, std::min(oldTop, (int)vec.size() - 1));
        }
    }
    updating_ = false;
    UpdateSlimScrolls();
}
void MainWindow::RefreshDetail() {
    // 原版空闲时执行日志显示启动信息；运行中显示当前任务；任务结束后保留最后一次任务的分片与日志。
    auto t = ActiveDetailTask();
    auto previous = detailTask_;
    if (!t) {
        if (!detailTask_) {
            if (!detailSegments_.empty() || ListView_GetItemCount(hFrag_) > 0) {
                detailSegments_.clear();
                SendMessageW(hFrag_, WM_SETREDRAW, FALSE, 0);
                ListView_SetItemCount(hFrag_, 0);
                SendMessageW(hFrag_, WM_SETREDRAW, TRUE, 0);
                InvalidateRect(hFrag_, nullptr, FALSE);
            }
            RefreshTaskLog();
            UpdateSlimScrolls();
            return;
        }
        // 队列里已经没有这个任务，但仍保留最后一条执行详情。
        t = detailTask_;
    }
    bool taskChanged = (previous != t);
    if (taskChanged) {
        detailTask_ = t;
        detailSegments_.clear();
        logTask_.reset();
        lastLogVersion_ = -1;
        lastLogLines_.clear();
        lastLogText_.clear();
        if (hLog_) SetWindowTextW(hLog_, L"");
    }
    auto all = t->Segments();
    // 完成的分片自动从执行详情中移除，只保留等待/下载中/失败的分片。
    std::vector<SegmentView> segs;
    segs.reserve(all.size());
    for (auto& s : all) {
        if (s.progress >= 10000 || s.status == L"完成") continue;
        segs.push_back(s);
    }
    bool sizeChanged = taskChanged || (segs.size() != detailSegments_.size());
    bool changed = sizeChanged;
    if (!sizeChanged) {
        for (size_t i = 0; i < segs.size(); ++i) {
            if (segs[i].name != detailSegments_[i].name || segs[i].status != detailSegments_[i].status || segs[i].progress != detailSegments_[i].progress) { changed = true; break; }
        }
    }
    if (!changed) {
        RefreshTaskLog();
        UpdateSlimScrolls();
        return;
    }
    detailSegments_ = std::move(segs);
    if (sizeChanged) {
        SendMessageW(hFrag_, WM_SETREDRAW, FALSE, 0);
        ListView_SetItemCount(hFrag_, (int)detailSegments_.size());
        SendMessageW(hFrag_, WM_SETREDRAW, TRUE, 0);
        // 分片窗口宽度按内容自适应，列表条目数变化时重新布局一次。
        Layout();
    }
    InvalidateRect(hFrag_, nullptr, FALSE);
    RefreshTaskLog();
    if (changed) ScrollLogToBottom();
    UpdateSlimScrolls();
}

void MainWindow::BeginNewTaskLog() {
    retainLog_ = false;
    startupLogVisible_ = false;
    startupLog_.clear();
    detailTask_.reset();
    logTask_.reset();
    lastLogVersion_ = -1;
    lastLogLines_.clear();
    lastLogText_.clear();
    if (hLog_) SetWindowTextW(hLog_, L"");
}

void MainWindow::ScrollLogToBottom() {
    if (!hLog_) return;
    const int lines = (int)SendMessageW(hLog_, EM_GETLINECOUNT, 0, 0);
    SendMessageW(hLog_, EM_LINESCROLL, 0, lines);
    SendMessageW(hLog_, WM_VSCROLL, SB_BOTTOM, 0);
}

void MainWindow::RefreshTaskLog() {
    auto t = detailTask_;
    if (!t) {
        logTask_.reset();
        lastLogVersion_ = -1;
        lastLogLines_.clear();
        std::wstring desired = startupLogVisible_ ? startupLog_ : L"";
        if (hLog_ && desired != lastLogText_) {
            SendMessageW(hLog_, WM_SETREDRAW, FALSE, 0);
            SetWindowTextW(hLog_, desired.c_str());
            SendMessageW(hLog_, WM_SETREDRAW, TRUE, 0);
            InvalidateRect(hLog_, nullptr, FALSE);
            lastLogText_ = desired;
        }
        return;
    }
    int ver = t->LogVersion();
    if (logTask_ == t && ver == lastLogVersion_) return;
    auto lines = t->TaskLogSnapshot();
    const bool sameTask = (logTask_ == t);
    const bool canAppend = sameTask && lastLogVersion_ >= 0
        && lastLogLines_.size() <= lines.size()
        && std::equal(lastLogLines_.begin(), lastLogLines_.end(), lines.begin());
    if (hLog_ && canAppend) {
        // 任务日志只追加；只把新增行写入编辑框，避免每次 SetWindowTextW 整段重绘造成闪烁。
        if (lines.size() > lastLogLines_.size()) {
            std::wstring add;
            for (size_t i = lastLogLines_.size(); i < lines.size(); ++i) {
                if (!lastLogText_.empty() || !add.empty()) add += L"\r\n";
                add += lines[i];
            }
            SendMessageW(hLog_, WM_SETREDRAW, FALSE, 0);
            int len = GetWindowTextLengthW(hLog_);
            SendMessageW(hLog_, EM_SETSEL, len, len);
            SendMessageW(hLog_, EM_REPLACESEL, FALSE, (LPARAM)add.c_str());
            SendMessageW(hLog_, WM_SETREDRAW, TRUE, 0);
            InvalidateRect(hLog_, nullptr, FALSE);
            lastLogText_ += add;
            ScrollLogToBottom();
        }
    } else {
        std::wstring text;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i) text += L"\r\n";
            text += lines[i];
        }
        if (hLog_ && (logTask_ != t || lastLogText_ != text)) {
            SendMessageW(hLog_, WM_SETREDRAW, FALSE, 0);
            SetWindowTextW(hLog_, text.c_str());
            SendMessageW(hLog_, WM_SETREDRAW, TRUE, 0);
            InvalidateRect(hLog_, nullptr, FALSE);
            lastLogText_ = text;
            if (!text.empty()) ScrollLogToBottom();
        }
    }
    logTask_ = t;
    lastLogVersion_ = ver;
    lastLogLines_ = std::move(lines);
}

std::shared_ptr<DownloadTask> MainWindow::ActiveDetailTask() {
    // 多个任务并行时，允许用户选中另一个“正在执行”的任务查看详情；
    // 选中等待/失败任务时仍回退到第一个活动任务，不会把详情切走。
    if (selected_ && selected_->IsActive()) return selected_;
    for (auto& t : queue_) {
        if (t->IsActive()) return t;
    }
    return nullptr;
}

std::shared_ptr<DownloadTask> MainWindow::SelectedTask() {
    HWND list = activeTab_ == 0 ? hQueue_ : hFailQueue_;
    int idx = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    auto& vec = activeTab_ == 0 ? queue_ : failed_;
    if (idx >= 0 && idx < (int)vec.size()) return vec[idx];
    return nullptr;
}
void MainWindow::SelectTask(const std::shared_ptr<DownloadTask>& t) {
    selected_ = t;
    if (!t) return;
    HWND list = activeTab_ == 0 ? hQueue_ : hFailQueue_;
    auto& vec = activeTab_ == 0 ? queue_ : failed_;
    for (size_t i = 0; i < vec.size(); ++i) if (vec[i]->Id() == t->Id()) {
        ListView_SetItemState(list, (int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        break;
    }
}
void MainWindow::AddTaskFromInput() {
    std::wstring url = GetWindowTextStr(hUrl_);
    std::wstring name = GetWindowTextStr(hName_);
    if (TrimW(url).empty()) { MessageBoxW(hwnd_, L"请先输入 M3U8 链接或文件路径。", L"提示", MB_OK); return; }
    if (TrimW(name).empty()) name = BaseNameForTask(url);
    AddTask(name, TrimW(url), opts_, false);
    SetWindowTextW(hUrl_, L"");
    SetWindowTextW(hName_, L"");
}
void MainWindow::AttachTaskCallback(const std::shared_ptr<DownloadTask>& t) {
    if (!t || !hwnd_) return;
    HWND h = hwnd_;
    t->SetOnFinished([h]() { PostMessageW(h, WM_APP_TASK_DONE, 0, 0); });
}
void MainWindow::AddTask(const std::wstring& name, const std::wstring& url, const TaskOptions& opt, bool autoStart) {
    TaskOptions o = opt;
    if (o.headers.empty()) {
        std::vector<std::wstring> hs;
        for (auto& l : SplitW(customHeaders_, L'\n')) if (!TrimW(l).empty()) hs.push_back(TrimW(l));
        o.headers = hs;
    }
    auto t = std::make_shared<DownloadTask>(nextId_++, name, url, o);
    AttachTaskCallback(t);
    t->SetAutoStart(autoStart);
    queue_.push_back(t);
    selected_ = t;
    if (autoStart) StartTask(t);
    SaveBackup();
    RefreshQueue();
}
void MainWindow::AddFolderTask(const std::wstring& path) {
    std::wstring p = TrimW(path);
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.empty()) return;
    std::wstring name = p;
    size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash + 1 < name.size()) name = name.substr(slash + 1);
    AddTask(name, L"folder:" + p, opts_, false);
    Logger::Inst().Line(L"已添加下载目录：" + p);
}

void MainWindow::ApplyFolderTask(const std::shared_ptr<DownloadTask>& t) {
    if (!t) return;
    std::wstring path = FolderTaskPath(t->Url());
    if (path.empty()) return;
    EnsureDir(path);
    outputDir_ = path;
    RebuildTaskOptions();
    opts_.outputDir = outputDir_;
    // 已经排队但尚未开始的任务，也切换到新目录；正在下载的任务不受影响。
    for (auto& q : queue_) {
        if (q->State() == TaskState::Waiting && !IsFolderTaskUrl(q->Url())) q->SetOutputDir(path);
    }
    t->MarkDone(L"下载目录已更改");
    Logger::Inst().Line(L"下载目录已更改-" + path);
    SaveBackup();
    RefreshQueue();
    RefreshDetail();
    RefreshStatus();
}

bool MainWindow::PromptVariantSelection(const std::shared_ptr<DownloadTask>& t) {
    if (!t) return false;
    std::vector<M3U8Variant> variants;
    std::wstring err;
    Logger::Inst().Line(L"手动选择码流：正在读取多码流列表");
    if (!t->ProbeVariants(variants, err)) {
        Logger::Inst().Line(L"码流探测失败，按自动匹配继续" + (err.empty() ? std::wstring() : L"：" + err));
        return true;
    }
    if (variants.empty()) return true;
    if (variants.size() == 1) {
        t->SetSelectedVariant(variants[0].url);
        return true;
    }
    int sel = ShowVariantDialog(hwnd_, font_, t->Name(), variants);
    if (sel < 0) {
        Logger::Inst().Line(L"已取消手动选择码流，任务未启动");
        return false;
    }
    t->SetSelectedVariant(variants[sel].url);
    std::wstring desc = variants[sel].resolution.empty() ? L"未知分辨率" : variants[sel].resolution;
    if (variants[sel].bandwidth > 0) desc += L" " + std::to_wstring(variants[sel].bandwidth / 1000) + L" kbps";
    Logger::Inst().Line(L"手动选择码流：" + desc);
    return true;
}

void MainWindow::StartTask(const std::shared_ptr<DownloadTask>& t) {
    if (!t) return;
    // 独立音轨子任务由父任务结束后自动放行，用户点“全部开始”时不提前启动。
    if (t->IsAudioChild() && !t->AutoStart()) return;
    if (IsFolderTaskUrl(t->Url())) {
        ApplyFolderTask(t);
        return;
    }
    allPaused_ = false;
    if (opts_.manualVariant && t->SelectedVariant().empty()
        && (t->State() == TaskState::Waiting || t->State() == TaskState::Failed || t->State() == TaskState::Canceled)) {
        if (!PromptVariantSelection(t)) {
            t->SetAutoStart(false);
            RefreshQueue();
            return;
        }
    }
    t->SetAutoStart(true);
    if (ShutdownGate::Inst().Armed()) {
        ShutdownGate::Inst().Cancel(L"检测到新任务启动，自动取消关机");
    }
    if (opts_.postEnabled && opts_.postOnlyAfterAll) {
        postAllArmed_ = true;
        postAllTriggered_ = false;
    }
    sleepArmed_ = true;
    sleepTriggered_ = false;
    shutdownArmed_ = true;
    shutdownTriggered_ = false;
    EnforceTaskLimit();
    int active = ActiveTaskCount();
    if (active >= maxTasks_) {
        // 失败/取消的任务因并发上限暂时排不上：先回收旧 worker 并转回“等待中”，
        // 否则它会带着 Failed 状态留在队列里，被 OnTimer 当成新失败任务再次移回失败队列。
        if (t->State() == TaskState::Failed || t->State() == TaskState::Canceled) {
            t->PrepareRerun();
        }
        Logger::Inst().Line(L"当前同时下载任务数为 " + std::to_wstring(maxTasks_) + L"，任务已排队");
        return;
    }
    if (t->State() == TaskState::Waiting || (t->State() == TaskState::Failed || t->State() == TaskState::Canceled)) {
        // 因任务并发限制转入等待的任务仍持有原 worker；这里恢复原进度，
        // 不能再次 Start()，否则会重新解析并丢失已下载分片。
        if (t->State() == TaskState::Waiting && t->IsLimitPaused()) {
            t->Resume();
        } else {
            BeginNewTaskLog();
            t->Start();
        }
        sleepArmed_ = true;
    } else if (t->State() == TaskState::Paused) {
        t->Resume();
    }
    RefreshQueue();
}
void MainWindow::StartAll() {
    // “全部开始”标记整个等待队列，而不是只启动当前空槽对应的任务：
    // 串行模式先启动 1 个，其余任务在槽位释放后由定时器继续启动。
    // 手动暂停的任务也在这里显式恢复；普通定时调度不会自动恢复它。
    allPaused_ = false;
    for (auto& t : queue_) {
        if (IsFolderTaskUrl(t->Url())) continue;   // 目录任务由 PumpTasks 立即处理
        if (t->IsAudioChild()) continue;           // 独立音轨由父任务结束后放行
        if (t->State() == TaskState::Waiting) {
            t->SetAutoStart(true);
        } else if (t->State() == TaskState::Paused) {
            t->SetAutoStart(true);
            t->Resume();
        }
    }
    PumpTasks();
    RefreshQueue();
}
void MainWindow::PauseAll() {
    allPaused_ = true;
    int paused = 0;
    int merging = 0;
    for (auto& t : queue_) {
        // 等待任务一并取消自动启动，避免暂停后又从队列自动补位。
        t->SetAutoStart(false);
        if (t->State() == TaskState::Parsing || t->State() == TaskState::Downloading) {
            t->Pause();
            ++paused;
        } else if (t->State() == TaskState::Merging) {
            ++merging;
        }
    }
    Logger::Inst().Line(L"全部暂停：" + std::to_wstring(paused) + L" 个任务" +
        (merging > 0 ? L"，" + std::to_wstring(merging) + L" 个合并中任务将在合并完成后停止" : L""));
    RefreshQueue();
    RefreshDetail();
    RefreshStatus();
}
static bool IsDownloadSlotTask(const std::shared_ptr<DownloadTask>& t) {
    if (!t || t->IsPaused()) return false;
    TaskState s = t->State();
    // “同时下载任务数”只限制解析/下载阶段。合并/转码仍占用任务线程，
    // 但不应阻塞下一批下载，否则会表现为一批全部下载完才继续下一批。
    return s == TaskState::Parsing || s == TaskState::Downloading;
}

int MainWindow::ActiveTaskCount() const {
    int active = 0;
    for (auto& q : queue_) {
        // 手动暂停和因并发限制处于等待态的任务都不占任务槽位；
        // 手动暂停任务仍保留 worker，右键“继续”或“全部开始”后从原进度恢复。
        if (IsDownloadSlotTask(q)) active++;
    }
    return active;
}

void MainWindow::EnforceTaskLimit() {
    int active = ActiveTaskCount();
    // 调小任务并发：优先暂停较新的执行中任务，保留较早任务的进度。
    // 调大并发不在这里恢复任务；统一由 PumpTasks 按队列顺序补位，
    // 避免恢复顺序和用户看到的队列顺序不一致。
    if (active > maxTasks_) {
        for (auto it = queue_.rbegin(); it != queue_.rend() && active > maxTasks_; ++it) {
            auto& t = *it;
            if (!IsDownloadSlotTask(t)) continue;
            if (t->PauseForLimit()) active--;
        }
    }
}

void MainWindow::PumpTasks() {
    if (pumping_) return;
    // “全部暂停”期间不自动补位；只有“全部开始”或右键继续会解除。
    if (allPaused_) return;
    pumping_ = true;
    EnforceTaskLimit();
    // 复制队列快照：StartTask 可能弹出“手动选择码流”模态框，期间定时器会重入。
    std::vector<std::shared_ptr<DownloadTask>> snapshot = queue_;
    for (auto& t : snapshot) {
        if (IsDownloadSlotTask(t)) continue;
        if (std::find(queue_.begin(), queue_.end(), t) == queue_.end()) continue;
        if (IsFolderTaskUrl(t->Url())) {
            // 目录任务不占下载槽位，加入队列后由调度器立即切换输出目录。
            if (t->State() == TaskState::Waiting) StartTask(t);
            continue;
        }
        // 让位等待的任务可能停在 Waiting（解析中让位）或 Paused（旧状态残留）两种形态，
        // 只要带 limitPaused_ 标记都应自动补位，不再依赖当前状态。
        if (t->State() != TaskState::Waiting && !t->IsLimitPaused()) continue;
        if (t->IsAudioChild() && !t->AutoStart()) continue;
        if (ActiveTaskCount() >= maxTasks_) break;
        if (t->IsLimitPaused()) {
            // 因并发限制暂停的任务保留 worker 和已下载分片，直接恢复原进度。
            t->Resume();
            continue;
        }
        if (t->AutoStart()) StartTask(t);
    }
    pumping_ = false;
}
std::shared_ptr<DownloadTask> MainWindow::PauseTarget() {
    // 选中的任务可操作时优先响应它；否则自动落到当前任务上。
    auto sel = SelectedTask();
    if (sel && sel->IsRunning()) return sel;
    for (auto& t : queue_) if (t->IsPaused()) return t;
    for (auto& t : queue_) if (t->IsRunning()) return t;
    return nullptr;
}
void MainWindow::TogglePause() {
    auto t = PauseTarget();
    if (!t) return;
    if (t->IsPaused()) t->Resume();
    else t->Pause();
    RefreshQueue();
    RefreshDetail();
    RefreshStatus();
}
void MainWindow::ClearQueue() {
    BeginNewTaskLog();
    if (activeTab_ == 1) {
        for (auto& t : failed_) {
            std::wstring temp = t->TempDir();
            if (temp.empty()) temp = FindExistingTempDir(outputDir_.empty() ? JoinPath(GetExeDir(), L"output") : outputDir_, t->Name(), t->Id());
            if (!temp.empty()) DeleteDirRecursive(temp);
        }
        failed_.clear();
        SaveBackup();
        RefreshQueue();
        RefreshDetail();
        RefreshStatus();
        UpdateSlimScrolls();
        return;
    }
    // 清空队列必须把暂停中的任务也清掉；活动任务先取消，交给退休列表在后台回收，
    // 避免 UI 线程 Join 网络线程导致按钮看起来“没反应”。
    for (auto& t : queue_) {
        std::wstring temp = t->TempDir();
        if (temp.empty()) temp = FindExistingTempDir(outputDir_.empty() ? JoinPath(GetExeDir(), L"output") : outputDir_, t->Name(), t->Id());
        if (t->IsActive()) {
            t->Cancel();
            retired_.push_back(t);
            if (!temp.empty()) pendingCleanup_.push_back(temp);
        } else if (!temp.empty()) {
            DeleteDirRecursive(temp);
        }
    }
    queue_.clear();
    selected_.reset();
    allPaused_ = false;
    logTask_.reset();
    lastLogVersion_ = -1;
    postAllArmed_ = false;
    postAllTriggered_ = false;
    shutdownArmed_ = false;
    shutdownTriggered_ = false;
    if (ShutdownGate::Inst().Armed()) ShutdownGate::Inst().Cancel(L"队列已清空");
    SaveBackup();
    RefreshQueue();
    RefreshDetail();
    RefreshStatus();
    UpdateSlimScrolls();
    Logger::Inst().Line(L"队列已清空");
}
void MainWindow::SaveBackup() {
    if (!backupEnabled_) return;
    std::wstring path = JoinPath(GetExeDir(), L"bakup.txt");
    std::string text;
    for (auto& t : queue_) {
        if (t->IsDone() || IsFolderTaskUrl(t->Url()) || t->IsAudioChild()) continue;
        text += WideToGbk(t->Name() + L"," + t->Url() + L"\r\n");
    }
    WriteFileTextUtf8(path, text);
}
void MainWindow::LoadBackup() {
    std::wstring path = JoinPath(GetExeDir(), L"bakup.txt");
    if (!FileExists(path)) return;
    std::string raw = ReadFileTextUtf8(path);
    std::wstring text = GbkToWide(raw);
    if (text.empty()) text = Utf8ToWide(raw);
    // 批量恢复：不逐条 SaveBackup/RefreshQueue，减少启动时的磁盘和重绘开销。
    for (auto& line : SplitW(text, L'\n')) {
        std::wstring s = TrimW(line);
        if (s.empty()) continue;
        size_t comma = s.find(L',');
        if (comma == std::wstring::npos) continue;
        std::wstring name = TrimW(s.substr(0, comma));
        std::wstring url = TrimW(s.substr(comma + 1));
        if (url.empty()) continue;
        TaskOptions o = opts_;
        if (o.headers.empty()) {
            std::vector<std::wstring> hs;
            for (auto& h : SplitW(customHeaders_, L'\n')) if (!TrimW(h).empty()) hs.push_back(TrimW(h));
            o.headers = hs;
        }
        auto t = std::make_shared<DownloadTask>(nextId_++, name, url, o);
        AttachTaskCallback(t);
        t->SetAutoStart(false);
        queue_.push_back(t);
    }
    if (!queue_.empty()) {
        selected_ = queue_.front();
        RefreshQueue();
    }
}
void MainWindow::EnsureDefaultFiles() {
    std::wstring dir = GetExeDir();
    EnsureDir(JoinPath(dir, L"plugin"));
    EnsureDir(JoinPath(dir, L"output"));
    auto ensure = [&](const wchar_t* name, const char* text) {
        std::wstring p = JoinPath(dir, name);
        if (!FileExists(p)) WriteFileTextUtf8(p, text);
    };
    ensure(L"缓存设置.json",
        "{\n    \"配置\": {\n        \"/\": -1,\n        \"/info\": -1\n    }\n}\n");
    ensure(L"view-info.json",
        "[\n    {\n        \"bind\": \"\",\n        \"ext\": {\n            \"labels\": []\n        },\n        \"labels\": [],\n        \"name\": \"\",\n        \"url\": \"/info\"\n    },\n    {\n        \"bind\": \"\",\n        \"ext\": {\n            \"labels\": []\n        },\n        \"labels\": [],\n        \"name\": \"\",\n        \"url\": \"/\"\n    }\n]\n");
    ensure(L"static-module-info.json", "[]\n");
    ensure(L"aria2.conf",
        "disk-cache=32M\nfile-allocation=falloc\ncontinue=true\ndisable-ipv6=true\nenable-rpc=true\nrpc-allow-origin-all=true\nrpc-listen-all=true\nrpc-listen-port=6800\ncheck-certificate=false\nallow-overwrite=true\nshow-console-readout=false\nuser-agent=Transmission/2.77\n#请勿修改本配置,会自动覆盖\n");
    ensure(L"aria2.bconf",
        "disk-cache=32M\nfile-allocation=falloc\ncontinue=true\ndisable-ipv6=true\nenable-rpc=true\nrpc-allow-origin-all=true\nrpc-listen-all=true\nrpc-listen-port={1}\ncheck-certificate=false\nallow-overwrite=true\nshow-console-readout=false\nuser-agent=Transmission/2.77\n#请勿修改本配置,会自动覆盖\n");
    ensure(L"bakup.txt", "");
    ensure(L"ERROR.txt", "");
    std::wstring lock = JoinPath(dir, L"Aria2.lock");
    wchar_t pid[32]; swprintf_s(pid, L"%lu", GetCurrentProcessId());
    WriteFileTextUtf8(lock, WideToUtf8(pid));
}

LRESULT MainWindow::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rc{}; GetClientRect(h, &rc);
        FillRect(dc, &rc, bgBrush_);
        DrawTabs(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) return 0;
        Layout();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED: {
        int newDpi = (int)HIWORD(wp);
        if (newDpi > 0) dpi_ = (int)GetLayoutDpiForDpi((UINT)newDpi);
        ApplyFonts();
        if (lp) {
            RECT* suggested = (RECT*)lp;
            SetWindowPos(h, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        Layout();
        DrawMenuBar(h);
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_ID) OnTimer();
        else if (wp == HOVER_TIMER_ID) OnHoverTimer();
        return 0;
    case WM_LBUTTONUP: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (y >= DpiScale(TAB_Y, dpi_) && y < DpiScale(LIST_Y, dpi_)) {
            int t = -1;
            if (x >= DpiScale(8, dpi_) && x < DpiScale(112, dpi_)) t = 0;
            else if (x >= DpiScale(114, dpi_) && x < DpiScale(218, dpi_)) t = 1;
            if (t >= 0) SwitchTab(t);
            return 0;
        }
        break;
    }
    case WM_VSCROLL: {
        HWND bar = (HWND)lp;
        if (bar == hQueueScroll_ || bar == hFailScroll_ || bar == hFragScroll_ || bar == hLogScroll_) {
            OnScrollBar(bar, LOWORD(wp), HIWORD(wp));
            return 0;
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == 1005) AddTaskFromInput();
        else if (id == 1103) ClearQueue();
        else if (id == 1104) StartAll();
        else if (id == 1109) PauseAll();
        else if (id >= 30000) OnMenuCommand(id);
        return 0;
    }
    case WM_NOTIFY:
        return OnNotify((LPNMHDR)lp);
    case WM_MEASUREITEM: {
        auto mis = (MEASUREITEMSTRUCT*)lp;
        if (mis && mis->CtlType == ODT_MENU) {
            auto it = menuCheckedText_.find((int)mis->itemID);
            std::wstring text = (it == menuCheckedText_.end()) ? L"" : it->second;
            HDC dc = GetDC(h);
            HGDIOBJ old = SelectObject(dc, font_);
            SIZE sz{};
            GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &sz);
            SelectObject(dc, old);
            ReleaseDC(h, dc);
            if (menuCompact_) {
                // 右键菜单：左右各留 10px，宽度刚好容纳菜单文字。
                mis->itemWidth = (UINT)(sz.cx + DpiScale(20, dpi_));
                mis->itemHeight = (UINT)DpiScale(22, dpi_);
            } else {
                mis->itemWidth = (UINT)(sz.cx + DpiScale(76, dpi_));
                mis->itemHeight = (UINT)DpiScale(24, dpi_);
            }
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto dis = (DRAWITEMSTRUCT*)lp;
        if (dis && dis->CtlType == ODT_MENU) {
            auto it = menuCheckedText_.find((int)dis->itemID);
            std::wstring text = (it == menuCheckedText_.end()) ? L"" : it->second;
            bool selected = (dis->itemState & ODS_SELECTED) != 0;
            bool disabled = (dis->itemState & (ODS_DISABLED | ODS_GRAYED)) != 0;
            FillRect(dis->hDC, &dis->rcItem, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_MENU));
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, disabled ? GetSysColor(COLOR_GRAYTEXT) :
                (selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : GetSysColor(COLOR_MENUTEXT)));
            HGDIOBJ old = SelectObject(dis->hDC, font_);
            if (menuCompact_) {
                // 列表右键菜单：没有勾选列，文字居中于左右 10px 边距内。
                RECT tr = dis->rcItem;
                tr.left += DpiScale(10, dpi_);
                tr.right -= DpiScale(10, dpi_);
                DrawTextW(dis->hDC, text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
                SelectObject(dis->hDC, old);
                return TRUE;
            }
            RECT tr = dis->rcItem;
            tr.left += DpiScale(10, dpi_);
            tr.right -= DpiScale(32, dpi_);
            DrawTextW(dis->hDC, text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
            RECT cr = dis->rcItem;
            cr.left = cr.right - DpiScale(28, dpi_);
            cr.right -= DpiScale(4, dpi_);
            DrawTextW(dis->hDC, L"√", -1, &cr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
            SelectObject(dis->hDC, old);
            return TRUE;
        }
        break;
    }
    case WM_DROPFILES:
        OnDropFiles((HDROP)wp);
        return 0;
    case WM_APP_HTTP_TASK:
        OnHttpTask((HttpTask*)lp);
        return 0;
    case WM_APP_TASK_DONE:
        // 任务线程结束的即时通知：立刻清理完成任务并启动下一个，不等 500ms 定时器。
        OnTimer();
        return 0;
    case WM_APP_UPDATE_AVAILABLE: {
        auto* result = (UpdateCheckResult*)lp;
        updateCheckInProgress_ = false;
        if (result) {
            HandleUpdateCheckResult(result->success, result->manual, result->latestTag,
                result->releaseUrl, result->notes, result->error);
            delete result;
        }
        return 0;
    }
    case WM_APP_RESTORE_INPUT: {
        HWND target = lastEditFocus_;
        if ((!target || !IsWindow(target))) {
            if (urlSelStart_ >= 0 || GetWindowTextLengthW(hUrl_) > 0) target = hUrl_;
            else if (nameSelStart_ >= 0 || GetWindowTextLengthW(hName_) > 0) target = hName_;
        }
        HWND focus = GetFocus();
        if (target && IsWindow(target) && (focus == h || focus == nullptr)) {
            SetFocus(target);
            int s = (target == hUrl_) ? urlSelStart_ : nameSelStart_;
            int e = (target == hUrl_) ? urlSelEnd_ : nameSelEnd_;
            if (s >= 0 && e >= 0) SendMessageW(target, EM_SETSEL, (WPARAM)s, (LPARAM)e);
            RedrawWindow(target, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        SetBkColor(dc, RGB(240, 240, 240));
        return (LRESULT)bgBrush_;
    }
    case WM_ACTIVATE:
        // 切回主窗口时如果焦点只回到主窗口（没有回到某个子控件），恢复到最近使用的输入框，
        // 这样输入框的文本、光标和选中高亮不会被窗口切换“吃掉”。
        if (LOWORD(wp) != WA_INACTIVE) {
            // 切回窗口时优先恢复最近使用的输入框。若 Windows 只把焦点还给主窗口，
            // 强制把焦点放回输入框，避免选中高亮/光标被激活流程吞掉。
            HWND target = lastEditFocus_;
            if (!target || !IsWindow(target)) {
                if (urlSelStart_ >= 0 || GetWindowTextLengthW(hUrl_) > 0) target = hUrl_;
                else if (nameSelStart_ >= 0 || GetWindowTextLengthW(hName_) > 0) target = hName_;
            }
            if (target && IsWindow(target)) {
                HWND focus = GetFocus();
                if (focus == h || focus == nullptr || focus == target) {
                    SetFocus(target);
                    int s = (target == hUrl_) ? urlSelStart_ : nameSelStart_;
                    int e = (target == hUrl_) ? urlSelEnd_ : nameSelEnd_;
                    if (s >= 0 && e >= 0) SendMessageW(target, EM_SETSEL, (WPARAM)s, (LPARAM)e);
                }
                // 激活过程中 Windows 可能稍后又把焦点还给主窗口；投递一条消息，
                // 等激活流程结束后再恢复一次输入框焦点和选区。
                PostMessage(hwnd_, WM_APP_RESTORE_INPUT, 0, 0);
            }
        }
        if (LOWORD(wp) == WA_INACTIVE) {
            // 切走之前先保存输入法状态（中英文、全半角、软键盘开合）。
            HWND ef = GetFocus();
            if (ef == hUrl_ || ef == hName_) {
                HIMC himc = ImmGetContext(ef);
                if (himc) {
                    DWORD conv = 0, sent = 0;
                    BOOL open = ImmGetOpenStatus(himc);
                    if (ImmGetConversionStatus(himc, &conv, &sent)) {
                        if (ef == hUrl_) { urlImeConv_ = conv; urlImeSent_ = sent; urlImeSaved_ = TRUE; }
                        else { nameImeConv_ = conv; nameImeSent_ = sent; nameImeSaved_ = TRUE; }
                    }
                    if (ef == hUrl_) urlImeOpen_ = open;
                    else nameImeOpen_ = open;
                    ImmReleaseContext(ef, himc);
                }
            }
            HideTaskTip();
        }
        // 切回主窗口时重绘输入框，保证 ES_NOHIDESEL 保存的选中高亮可见。
        if (hUrl_) RedrawWindow(hUrl_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        if (hName_) RedrawWindow(hName_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        break;
    case WM_CLOSE: {
        int active = 0;
        for (auto& t : queue_) if (t->IsActive()) active++;
        if (active > 0 && !closing_) {
            if (MessageBoxW(h, L"当前还有任务正在下载，确定退出吗？", L"确认退出", MB_YESNO) != IDYES) return 0;
        }
        closing_ = true;
        KillTimer(h, TIMER_ID);
        if (ShutdownGate::Inst().Armed()) ShutdownGate::Inst().Cancel(L"程序退出");
        UnloadPlugins();
        if (httpStarted_) { http_.Stop(); httpStarted_ = false; }
        for (auto& t : queue_) t->Cancel();
        for (auto& t : retired_) t->Cancel();
        // 关闭时不做无限 Join：先杀掉 aria2 并结束进程。
        // 不在这里清空 bakup.txt，保留最后一次队列备份，避免异常退出后任务数据丢失。
        // 仍在运行的下载线程会随进程退出，避免暂停/网络卡住时关窗等待数秒。
        Aria2Client::Inst().StopFast();
        Logger::Inst().FlushToDisk();
        ExitProcess(0);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_GETMINMAXINFO: {
        auto mmi = (MINMAXINFO*)lp;
        RECT rc{ 0, 0, DpiScale(BASE_W, dpi_), DpiScale(BASE_H, dpi_) };
        DWORD style = (DWORD)GetWindowLongPtrW(h, GWL_STYLE);
        DWORD ex = (DWORD)GetWindowLongPtrW(h, GWL_EXSTYLE);
        AdjustWindowRectEx(&rc, style, FALSE, ex);
        mmi->ptMinTrackSize.x = rc.right - rc.left;
        mmi->ptMinTrackSize.y = rc.bottom - rc.top;
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}


void MainWindow::SwitchTab(int t) {
    if (t < 0 || t > 1 || t == activeTab_) return;
    activeTab_ = t;
    ShowWindow(hQueue_, t == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(hFailQueue_, t == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(hQueueScroll_, t == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(hFailScroll_, t == 1 ? SW_SHOW : SW_HIDE);
    selected_.reset();
    RefreshQueue();
    RefreshDetail();
    HideNativeScrollbars();
    UpdateSlimScrolls();
    RECT rc{}; GetClientRect(hwnd_, &rc);
    RECT tabRect{ 0, DpiScale(TAB_Y, dpi_), rc.right, DpiScale(LIST_Y, dpi_) };
    InvalidateRect(hwnd_, &tabRect, FALSE);
}
void MainWindow::DrawTabs(HDC dc) {
    int y = DpiScale(TAB_Y, dpi_);
    int h = DpiScale(LIST_Y - TAB_Y, dpi_);
    int w1 = DpiScale(104, dpi_);
    int w2 = DpiScale(104, dpi_);
    HBRUSH border = CreateSolidBrush(RGB(160, 160, 160));
    HBRUSH white = (HBRUSH)GetStockObject(WHITE_BRUSH);
    auto drawTab = [&](int x, int w, const std::wstring& text, bool active) {
        RECT r{ x, y, x + w, y + h };
        FillRect(dc, &r, active ? white : bgBrush_);
        FrameRect(dc, &r, border);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, active ? RGB(0, 0, 0) : RGB(90, 90, 90));
        SelectObject(dc, font_);
        RECT tr = r;
        DrawTextW(dc, text.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    };
    std::wstring t1 = L"当前队列";
    std::wstring t2 = L"失败队列";
    if (!queue_.empty()) t1 += L"(" + std::to_wstring(queue_.size()) + L")";
    if (!failed_.empty()) t2 += L"(" + std::to_wstring(failed_.size()) + L")";
    int x1 = DpiScale(8, dpi_);
    int x2 = DpiScale(114, dpi_);
    drawTab(x1, w1, t1, activeTab_ == 0);
    drawTab(x2, w2, t2, activeTab_ == 1);
    DeleteObject(border);
}

HMENU MainWindow::BuildMenuFor(int which) {
    HMENU top = CreatePopupMenu();
    auto item = [&](HMENU m, int id, const wchar_t* text, bool checked = false, UINT extra = 0) {
        if (checked) {
            // 原生菜单的加速键列无法覆盖子菜单“>”箭头所在的右边界；
            // 这里对勾选项使用 owner-draw，把 √ 直接画在条目最右侧。
            menuCheckedText_[id] = text;
            AppendMenuW(m, MF_OWNERDRAW | extra, id, (LPTSTR)(INT_PTR)id);
            return;
        }
        AppendMenuW(m, MF_STRING | extra, id, text);
    };
    auto sep = [&](HMENU m) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
    if (which == 0) {
        item(top, IDM_BASIC_IMPORT, L"导入配置");
        item(top, IDM_BASIC_MAXTASKS, L"修改同时下载任务数");
        item(top, IDM_BASIC_SEGTHREADS, L"修改分片同时下载数");
        item(top, IDM_BASIC_RETRIES, L"修改重试次数");
        item(top, IDM_BASIC_TIMEOUT, L"修改连接超时");
        item(top, IDM_BASIC_ARIA2, L"更改Aria2配置");
        sep(top);
        item(top, IDM_BASIC_OPENOUT, L"打开当前下载目录");
    } else if (which == 1) {
        item(top, IDM_DL_HEADERS, L"自定义协议头");
        item(top, IDM_DL_IGNORE, L"分片忽略失败", opts_.ignoreFailed);
        item(top, IDM_DL_VERIFY, L"启用数据校验", opts_.verifySegments);
        item(top, IDM_DL_FORCE, L"强制使用内置下载", opts_.forceBuiltin);
        item(top, IDM_DL_PROXY, L"设置代理");
        item(top, IDM_DL_MANUAL, L"手动选择码流", opts_.manualVariant);
        HMENU pack = CreatePopupMenu();
        item(pack, IDM_DL_PRE, L"启用预合并", opts_.preMerge);
        sep(pack);
        HMENU concat = CreatePopupMenu();
        item(concat, IDM_DL_CONCAT_FORCE, L"强制启用", opts_.concatMode == 1);
        item(concat, IDM_DL_CONCAT_DISABLE, L"强制禁用", opts_.concatMode == 2);
        item(concat, IDM_DL_CONCAT_NO_PRE, L"禁用预封装", opts_.concatMode == 3);
        AppendMenuW(pack, MF_POPUP, (UINT_PTR)concat, L"concat相关");
        sep(pack);
        item(pack, IDM_DL_MP4, L"MP4", opts_.mergeMode == MergeMP4);
        item(pack, IDM_DL_FLV, L"FLV", opts_.mergeMode == MergeFLV);
        item(pack, IDM_DL_TS, L"TS", opts_.mergeMode == MergeTS);
        item(pack, IDM_DL_RAW, L"RAW", opts_.mergeMode == MergeRAW);
        item(pack, IDM_DL_NONE, L"禁用合并", opts_.mergeMode == MergeNone);
        AppendMenuW(top, MF_POPUP, (UINT_PTR)pack, L"封装方式");
        item(top, IDM_DL_KEEP, L"保留缓存", opts_.keepCache);
        item(top, IDM_DL_SPEED, L"设置限速");
    } else if (which == 2) {
        item(top, IDM_ADV_BACKUP, L"启用队列备份", backupEnabled_);
        item(top, IDM_ADV_NONET, L"禁用网络状态识别", noNetDetect_);
        item(top, IDM_ADV_NOVALID, L"禁用分片有效性校验", noValidation_);
        HMENU dec = CreatePopupMenu();
        item(dec, IDM_ADV_DEC_IGNORE, L"忽略解密", !opts_.decryptEnabled);
        item(dec, IDM_ADV_DEC_CBC, L"CBC", opts_.decryptEnabled && !opts_.decryptEcb);
        item(dec, IDM_ADV_DEC_ECB, L"ECB", opts_.decryptEnabled && opts_.decryptEcb);
        AppendMenuW(top, MF_POPUP, (UINT_PTR)dec, L"解密方式");
        HMENU post = CreatePopupMenu();
        item(post, IDM_ADV_POST, L"是否启用", postEnabled_);
        item(post, IDM_ADV_POSTCFG, L"配置");
        AppendMenuW(top, MF_POPUP, (UINT_PTR)post, L"后置处理");
        item(top, IDM_ADV_SHUTDOWN, L"完成后关机", shutdownWhenDone_);
        item(top, IDM_ADV_SLEEP, L"完成后睡眠", sleepWhenDone_);
    } else {
        item(top, IDM_OTHER_PLUGIN, L"插件管理");
        item(top, IDM_OTHER_TOPMOST, L"置顶", topmost_);
        HMENU tools = CreatePopupMenu();
        item(tools, IDM_OTHER_MERGE, L"合并助手");
        AppendMenuW(top, MF_POPUP, (UINT_PTR)tools, L"工具");
        item(top, IDM_OTHER_CHECKUPDATE, L"检查更新");
        item(top, IDM_OTHER_UPDATELOG, L"更新日志");
        item(top, IDM_OTHER_ABOUT, L"关于");
        item(top, IDM_OTHER_SPONSOR, L"赞助作者");
    }
    MENUINFO mi{};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIM_STYLE | MIM_APPLYTOSUBMENUS | MIM_BACKGROUND;
    mi.dwStyle = MNS_NOCHECK;
    mi.hbrBack = bgBrush_;
    SetMenuInfo(top, &mi);
    return top;
}

void MainWindow::InitNativeMenu() {
    HMENU bar = CreateMenu();
    const wchar_t* labels[4] = { L"基本", L"下载", L"高级", L"其他" };
    for (int i = 0; i < 4; ++i) {
        AppendMenuW(bar, MF_POPUP, (UINT_PTR)BuildMenuFor(i), labels[i]);
    }
    MENUINFO mi{};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
    mi.hbrBack = bgBrush_;
    SetMenuInfo(bar, &mi);
    hMenuBar_ = bar;
    SetMenu(hwnd_, hMenuBar_);
}

void MainWindow::RefreshNativeMenu() {
    if (!hwnd_) return;
    HMENU old = hMenuBar_;
    if (old) SetMenu(hwnd_, nullptr);
    HMENU bar = CreateMenu();
    const wchar_t* labels[4] = { L"基本", L"下载", L"高级", L"其他" };
    for (int i = 0; i < 4; ++i) {
        AppendMenuW(bar, MF_POPUP, (UINT_PTR)BuildMenuFor(i), labels[i]);
    }
    MENUINFO mi{};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
    mi.hbrBack = bgBrush_;
    SetMenuInfo(bar, &mi);
    hMenuBar_ = bar;
    SetMenu(hwnd_, hMenuBar_);
    DrawMenuBar(hwnd_);
    if (old) DestroyMenu(old);
}


void MainWindow::RebuildTaskOptions() {
    opts_.headers.clear();
    for (auto& l : SplitW(customHeaders_, L'\n')) if (!TrimW(l).empty()) opts_.headers.push_back(TrimW(l));
    opts_.proxy = proxy_;
    opts_.customKey = customKey_;
    opts_.outputDir = outputDir_;
    opts_.postEnabled = postEnabled_;
    opts_.postOnlyAfterAll = postOnlyAfterAll_;
    SetHttpProxy(proxy_);
}
void MainWindow::UpdateAria2Concurrency() {
    // 分片并发是每个任务的 worker 数，aria2 的全局队列上限必须至少覆盖
    // “同时任务数 × 每任务分片数”；运行中任务也会实时应用新设置，
    // 因此再按当前执行中任务的分片数兜底，避免调大时被旧上限截断。
    int tasks = std::max(1, std::min(maxTasks_, 64));
    int segments = std::max(1, std::min(opts_.segmentThreads, 64));
    int total = tasks * segments;
    int activeSegments = 0;
    for (auto& q : queue_) {
        if (IsDownloadSlotTask(q)) activeSegments += std::max(1, q->Options().segmentThreads);
    }
    total = std::max(total, activeSegments);
    if (total > 256) total = 256;
    Aria2Client::Inst().SetMaxConcurrentDownloads(total);
}

void MainWindow::OnMenuCommand(int id) {
    switch (id) {
    case IDM_BASIC_OPENOUT: {
        std::wstring dir = outputDir_;
        if (dir.empty()) dir = JoinPath(GetExeDir(), L"output");
        EnsureDir(dir);
        ShellExecuteW(hwnd_, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case IDM_BASIC_IMPORT: {
        wchar_t file[MAX_PATH] = L"";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = L"配置文件 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
        if (GetOpenFileNameW(&ofn)) {
            ImportConfigFile(file);
        }
        break;
    }
    case IDM_FAIL_EXPORT_DETAIL: {
        ExportFailedDetail();
        break;
    }
    case IDM_BASIC_MAXTASKS: {
        bool ok = false;
        std::wstring v = ShowInputDialog(hwnd_, L"修改同时下载任务数", L"同时下载任务数（1-64）：", std::to_wstring(maxTasks_), false, &ok);
        if (ok) {
            int n = _wtoi(TrimW(v).c_str());
            if (n < 1) n = 1; if (n > 64) n = 64;
            maxTasks_ = n;
            UpdateAria2Concurrency();
            Logger::Inst().Line(L"同时下载任务数已修改为：" + std::to_wstring(maxTasks_));
            // 调大时补位、调小时暂停多余任务，均立即执行。
            EnforceTaskLimit();
            UpdateAria2Concurrency();
            PumpTasks();
        }
        break;
    }
    case IDM_BASIC_SEGTHREADS: {
        bool ok = false;
        std::wstring v = ShowInputDialog(hwnd_, L"修改分片同时下载数", L"每个任务同时下载分片数（1-64）：", std::to_wstring(opts_.segmentThreads), false, &ok);
        if (ok) {
            int n = _wtoi(TrimW(v).c_str());
            if (n < 1) n = 1; if (n > 64) n = 64;
            opts_.segmentThreads = n;
            int updated = 0;
            int running = 0;
            for (auto& q : queue_) {
                if (q->IsActive() && !q->IsPaused()) ++running;
                q->SetSegmentThreads(n);
                ++updated;
            }
            for (auto& q : failed_) {
                q->SetSegmentThreads(n);
                ++updated;
            }
            UpdateAria2Concurrency();
            Logger::Inst().Line(L"分片同时下载数已修改为：" + std::to_wstring(n) +
                (running > 0 ? L"，运行中任务已实时生效" : (updated > 0 ? L"，等待任务已同步" : L"")));
        }
        break;
    }
    case IDM_BASIC_RETRIES: {
        bool ok = false;
        std::wstring v = ShowInputDialog(hwnd_, L"修改重试次数", L"分片下载失败重试次数（0-100）：", std::to_wstring(opts_.retries), false, &ok);
        if (ok) {
            int n = _wtoi(TrimW(v).c_str());
            if (n < 0) n = 0; if (n > 100) n = 100;
            opts_.retries = n;
            Logger::Inst().Line(L"重试次数已修改为：" + std::to_wstring(opts_.retries));
        }
        break;
    }
    case IDM_BASIC_TIMEOUT: {
        bool ok = false;
        std::wstring v = ShowInputDialog(hwnd_, L"修改连接超时", L"连接/接收超时秒数（5-300）：", std::to_wstring(timeoutSec_), false, &ok);
        if (ok) {
            int n = _wtoi(TrimW(v).c_str());
            if (n < 5) n = 5; if (n > 300) n = 300;
            timeoutSec_ = n;
            SetHttpTimeoutMs(timeoutSec_ * 1000);
            Logger::Inst().Line(L"连接超时已修改为：" + std::to_wstring(timeoutSec_) + L" 秒");
        }
        break;
    }
    case IDM_BASIC_ARIA2: {
        std::wstring conf = JoinPath(GetExeDir(), L"aria2.conf");
        if (GetFileAttributesW(conf.c_str()) == INVALID_FILE_ATTRIBUTES) EnsureDefaultFiles();
        ShellExecuteW(hwnd_, L"open", L"notepad.exe", (L"\"" + conf + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        break;
    }
    case IDM_DL_HEADERS: ShowHeadersDialog(); break;
    case IDM_DL_IGNORE: opts_.ignoreFailed = !opts_.ignoreFailed; Logger::Inst().Line(L"分片忽略失败：" + std::wstring(opts_.ignoreFailed ? L"开启" : L"关闭")); break;
    case IDM_DL_VERIFY: opts_.verifySegments = !opts_.verifySegments; break;
    case IDM_DL_FORCE: opts_.forceBuiltin = !opts_.forceBuiltin; break;
    case IDM_DL_PROXY: ShowProxyDialog(); break;
    case IDM_DL_MANUAL: opts_.manualVariant = !opts_.manualVariant; break;
    case IDM_DL_PRE: opts_.preMerge = !opts_.preMerge; break;
    case IDM_DL_CONCAT_FORCE: opts_.concatMode = (opts_.concatMode == 1 ? 0 : 1); break;
    case IDM_DL_CONCAT_DISABLE: opts_.concatMode = (opts_.concatMode == 2 ? 0 : 2); break;
    case IDM_DL_CONCAT_NO_PRE: opts_.concatMode = (opts_.concatMode == 3 ? 0 : 3); break;
    case IDM_DL_MP4: opts_.mergeMode = MergeMP4; break;
    case IDM_DL_FLV: opts_.mergeMode = MergeFLV; break;
    case IDM_DL_TS: opts_.mergeMode = MergeTS; break;
    case IDM_DL_RAW: opts_.mergeMode = MergeRAW; break;
    case IDM_DL_NONE: opts_.mergeMode = MergeNone; break;
    case IDM_DL_KEEP: opts_.keepCache = !opts_.keepCache; break;
    case IDM_DL_SPEED: {
        bool ok = false;
        std::wstring v = ShowInputDialog(hwnd_, L"设置限速", L"全局限速，单位 KB/s（0 表示不限速）：", std::to_wstring(speedLimitKB_), false, &ok);
        if (ok) {
            int n = _wtoi(TrimW(v).c_str());
            if (n < 0) n = 0;
            speedLimitKB_ = n;
            SetSpeedLimitKB(n);
            Logger::Inst().Line(L"全局限速已设置为：" + (n == 0 ? std::wstring(L"不限速") : std::to_wstring(n) + L" KB/s"));
        }
        break;
    }
    case IDM_ADV_BACKUP: backupEnabled_ = !backupEnabled_; if (backupEnabled_) SaveBackup(); break;
    case IDM_ADV_NONET:
        noNetDetect_ = !noNetDetect_;
        SetNetworkDetectEnabled(!noNetDetect_);
        Logger::Inst().Line(noNetDetect_ ? L"网络状态识别：已禁用" : L"网络状态识别：已启用");
        break;
    case IDM_ADV_NOVALID: noValidation_ = !noValidation_; opts_.noValidation = noValidation_; break;
    case IDM_ADV_DEC_IGNORE: opts_.decryptEnabled = false; break;
    case IDM_ADV_DEC_CBC: opts_.decryptEnabled = true; opts_.decryptEcb = false; break;
    case IDM_ADV_DEC_ECB: opts_.decryptEnabled = true; opts_.decryptEcb = true; break;
    case IDM_ADV_POST:
        postEnabled_ = !postEnabled_;
        opts_.postEnabled = postEnabled_;
        for (auto& q : queue_) q->SetPostConfig(postEnabled_, postOnlyAfterAll_, opts_.postCommand);
        break;
    case IDM_ADV_POSTCFG: ShowPostProcessDialog(); break;
    case IDM_ADV_SHUTDOWN:
        shutdownWhenDone_ = !shutdownWhenDone_;
        if (!shutdownWhenDone_ && ShutdownGate::Inst().Armed()) ShutdownGate::Inst().Cancel(L"已关闭完成后关机");
        Logger::Inst().Line(L"完成后关机：" + std::wstring(shutdownWhenDone_ ? L"开启" : L"关闭")
            + (shutdownDryRun_ ? L"（模拟模式）" : L""));
        break;
    case IDM_ADV_SLEEP:
        sleepWhenDone_ = !sleepWhenDone_;
        if (sleepWhenDone_ && queue_.empty() && failed_.empty()) sleepArmed_ = false;
        Logger::Inst().Line(L"完成后睡眠：" + std::wstring(sleepWhenDone_ ? L"开启" : L"关闭"));
        break;
    case IDM_OTHER_PLUGIN: ShowPluginDialog(); break;
    case IDM_OTHER_TOPMOST: topmost_ = !topmost_; SetWindowPos(hwnd_, topmost_ ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE); break;
    case IDM_OTHER_MERGE: ShowMergeAssistant(); break;
    case IDM_OTHER_CHECKUPDATE: StartUpdateCheck(true); break;
    case IDM_OTHER_UPDATELOG: ShowUpdateLogDialog(); break;
    case IDM_OTHER_ABOUT: ShowAboutDialog(); break;
    case IDM_OTHER_SPONSOR: ShowSponsorDialog(hwnd_, inst_, font_); break;
    default: break;
    }
    RebuildTaskOptions();
    RefreshNativeMenu();
}

void MainWindow::ParseStartupArgs() {
    ShutdownGate::Inst().Init(hwnd_, inst_, font_);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int testSeconds = 0;
    bool realTest = false;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if (a == L"--shutdown-dry-run") shutdownDryRun_ = true;
            else if (a == L"--shutdown-real") realTest = true;
            else if (a.rfind(L"--shutdown-seconds=", 0) == 0) {
                int n = _wtoi(a.substr(19).c_str());
                if (n >= 3) shutdownSeconds_ = n;
            } else if (a.rfind(L"--shutdown-test", 0) == 0) {
                if (a.rfind(L"--shutdown-test=", 0) == 0) testSeconds = _wtoi(a.substr(16).c_str());
                else testSeconds = 8;
                if (testSeconds < 3) testSeconds = 8;
            }
        }
        LocalFree(argv);
    }
    // 模拟验证默认 dry-run：只有显式 --shutdown-real 才会真正请求关机。
    if (testSeconds > 0 && !realTest) shutdownDryRun_ = true;
    ShutdownGate::Inst().SetDryRun(shutdownDryRun_);
    ShutdownGate::Inst().SetDefaultSeconds(shutdownSeconds_);
    Logger::Inst().Line(L"关机倒计时：" + std::to_wstring(shutdownSeconds_) + L" 秒" + (shutdownDryRun_ ? L"（模拟模式）" : L""));
    if (testSeconds > 0) {
        shutdownWhenDone_ = true;
        shutdownTriggered_ = true;
        Logger::Inst().Line(L"启动参数：关机模拟验证 " + std::to_wstring(testSeconds) + L" 秒");
        ShutdownGate::Inst().Arm(testSeconds);
    }
}

static const wchar_t* kRepoUrl = L"https://github.com/CC-Hua/M3U8-Batch-downloader";

// SysLink 不会自己打开网页，需要在父窗口的 WM_NOTIFY 里取链接地址并调用默认浏览器。
static bool HandleSysLinkNotify(LPARAM lp) {
    auto nh = (NMHDR*)lp;
    if (!nh) return false;
    if (nh->code == NM_CLICK || nh->code == NM_RETURN) {
        auto nl = (NMLINK*)lp;
        std::wstring url = nl->item.szUrl;
        if (!url.empty()) {
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return true;
    }
    return false;
}

struct AboutDlgCtx { bool done = false; };
static LRESULT CALLBACK AboutDlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto ctx = (AboutDlgCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        ctx = (AboutDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)ctx);
        return DefWindowProcW(h, msg, wp, lp);
    }
    switch (msg) {
    case WM_NOTIFY:
        if (HandleSysLinkNotify(lp)) return 0;
        break;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            if (ctx) ctx->done = true;
            DestroyWindow(h);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (ctx) ctx->done = true;
        DestroyWindow(h);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void MainWindow::ShowAboutDialog() {
    std::wstring msg =
        L"M3U8批量下载器_重制版_CCHua\n\n"
        L"和原版相比怎么样？\n"
        L"- 原版常用的功能都保留了：批量下载、M3U8 主/子列表、AES-128 加密、断点重试、FFmpeg 合并、HTTP 接口、.dxy 插件、配置与备份兼容。\n"
        L"- 整体功能覆盖原版约 90%~95%。\n"
        L"- 几处小差别：旧版插件的“增强接口”菜单暂不支持，插件配置项还没接上，合并助手有两处细节与原版不同，手动选码流偶尔会多弹一次。\n\n"
        L"重制版多了什么？\n"
        L"- 单个 exe 就能运行，不用另外安装 .NET、Python 或运行库；自带 32 位插件宿主，64 位系统也能继续用老的 .dxy 插件。\n"
        L"- 断网时任务显示“等待重连”，网络恢复后自动继续。\n"
        L"- 损坏的分片会校验并自动重试或跳过，减少合并出错。\n"
        L"- 一个任务结束马上开始下一个，不用干等；暂停、继续更顺手。\n"
        L"- 支持下载限速：在“下载 → 设置限速”里填全局限速（KB/s），填 0 表示不限速。\n"
        L"- 启动时自动检查新版本，可一键打开下载页；下载完成后可自动关机或睡眠。\n"
        L"- 高分屏（150% / 200% 缩放）下界面文字更清晰。\n\n"
        L"原程序作者：逍遥一仙\n"
        L"重制版作者：CCHua\n"
        L"重制工程：本机离线构建，无外部运行时依赖。";
    static bool aboutRegistered = false;
    if (!aboutRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = AboutDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"M3U8AboutWindow";
        RegisterClassExW(&wc);
        aboutRegistered = true;
    }
    UINT dpi = GetLayoutDpiForWindowCompat(hwnd_);
    HFONT dlgFont = CreateDpiFont(10, dpi);
    int clientW = ScaleForDpi(560, dpi), clientH = ScaleForDpi(440, dpi);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT wr{ 0, 0, clientW, clientH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    int wndW = wr.right - wr.left, wndH = wr.bottom - wr.top;
    RECT pr{}; GetWindowRect(hwnd_, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;
    AboutDlgCtx ctx;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"M3U8AboutWindow", L"关于", style, x, y, wndW, wndH,
        hwnd_, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) { if (dlgFont) DeleteObject(dlgFont); return; }
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
        ScaleForDpi(12, dpi), ScaleForDpi(12, dpi), clientW - ScaleForDpi(24, dpi), clientH - ScaleForDpi(96, dpi), dlg, (HMENU)1300, nullptr, nullptr);
    // 仓库地址单独占一行并用 SysLink 显示，点击后由 WM_NOTIFY 调用默认浏览器跳转。
    std::wstring linkText = std::wstring(L"重制版仓库：<a href=\"") + kRepoUrl + L"\">" + kRepoUrl + L"</a>";
    HWND link = CreateWindowExW(0, L"SysLink", linkText.c_str(), WS_CHILD | WS_VISIBLE,
        ScaleForDpi(14, dpi), clientH - ScaleForDpi(76, dpi), clientW - ScaleForDpi(24, dpi), ScaleForDpi(24, dpi),
        dlg, (HMENU)1301, nullptr, nullptr);
    HWND close = CreateWindowExW(0, L"BUTTON", L"关闭",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        (clientW - ScaleForDpi(88, dpi)) / 2, clientH - ScaleForDpi(12 + 32, dpi),
        ScaleForDpi(88, dpi), ScaleForDpi(32, dpi), dlg, (HMENU)IDCANCEL, nullptr, nullptr);
    for (HWND c : { edit, link, close }) SendMessageW(c, WM_SETFONT, (WPARAM)dlgFont, TRUE);
    std::wstring editText;
    for (wchar_t c : msg) {
        if (c == L'\n') editText.push_back(L'\r');
        editText.push_back(c);
    }
    SetWindowTextW(edit, editText.c_str());
    SendMessageW(edit, EM_SETSEL, 0, 0);
    EnableWindow(hwnd_, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(close);
    MSG loopMsg{};
    while (!ctx.done && GetMessageW(&loopMsg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &loopMsg)) {
            TranslateMessage(&loopMsg);
            DispatchMessageW(&loopMsg);
        }
    }
    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (dlgFont) DeleteObject(dlgFont);
    EnableWindow(hwnd_, TRUE);
    SetForegroundWindow(hwnd_);
}
struct UpdateLogDlgCtx { bool done = false; };

static LRESULT CALLBACK UpdateLogDlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto ctx = (UpdateLogDlgCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        ctx = (UpdateLogDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)ctx);
        return DefWindowProcW(h, msg, wp, lp);
    }
    switch (msg) {
    case WM_NOTIFY:
        if (HandleSysLinkNotify(lp)) return 0;
        break;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            if (ctx) ctx->done = true;
            DestroyWindow(h);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (ctx) ctx->done = true;
        DestroyWindow(h);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static std::wstring BuiltinUpdateLogText() {
    // 只列出最近 10 个已发布版本，更多历史更新点击下方仓库链接查看。
    return
        L"M3U8 批量下载器 重制版_CCHua\r\n"
        L"最近 10 个版本更新说明\r\n"
        L"\r\n"
        L"v0.0.43 右键菜单精简\r\n"
        L"- 任务列表右键菜单删除“重新开始”，保留：暂停任务 / 重命名 / 删除任务。\r\n"
        L"- 失败队列的“删除”同步改为“删除任务”。\r\n"
        L"\r\n"
        L"v0.0.42 读取重试与失败队列修复\r\n"
        L"- 读取 M3U8 主列表遇到网络类错误自动重试 2 次，KEY 下载同样重试 2 次。\r\n"
        L"- 修复失败队列重新入队时（任务列表已满）秒失败的问题；重新入队会清除旧失败状态，排在队尾执行。\r\n"
        L"- 修复停留在失败队列页签时，“当前队列(N)”表头计数不刷新的问题。\r\n"
        L"- 任务列表右键新增“重命名”（合并/转码中禁用）；右键菜单宽度收紧为刚好容纳文字。\r\n"
        L"- 全局日志去掉“任务失败：失败：”重复前缀。\r\n"
        L"\r\n"
        L"v0.0.41 更新提示与列表细节\r\n"
        L"- “检查更新”提示框新增“更新内容”，直接显示 Release 更新要点。\r\n"
        L"- 主界面按钮顺序调整为：清空队列 / 全部暂停 / 全部开始。\r\n"
        L"- 修复失败队列重新加入队列后偶发停在“暂停”状态的问题。\r\n"
        L"- 分片下载百分比精确到两位小数；“失败原因”列宽按表头收紧。\r\n"
        L"\r\n"
        L"v0.0.40 队列调度与 HTTP 续跑修复\r\n"
        L"- 修复右键删除任务后列表自动跳回顶部。\r\n"
        L"- 修复合并/转码占用下载槽位，导致下一批任务延迟启动的问题。\r\n"
        L"- 调度改为严格按队列顺序 FIFO，调整并发不会随机挑选任务。\r\n"
        L"- 修复 HTTP 接口写入的任务完成后，等待中的任务不继续执行的问题。\r\n"
        L"\r\n"
        L"v0.0.39 修复下载完成后不合并/转码\r\n"
        L"- 修复分片全部下载完成后任务停在“执行中 100%”，不进入合并和转码的问题。\r\n"
        L"\r\n"
        L"v0.0.38 全部暂停与暂停语义\r\n"
        L"- 主界面“暂停”改为“全部暂停”，等待中的任务不会自动补位。\r\n"
        L"- 同时下载任务数调小时，被暂停的任务回到“等待中”并保留已下载进度。\r\n"
        L"- 任务列表右键新增“暂停 / 继续”；合并中的任务等当前合并完成后再停止。\r\n"
        L"\r\n"
        L"v0.0.37 高 DPI 与启动更新检查\r\n"
        L"- 支持 Per-Monitor V2 高 DPI，跨屏拖动自动重建字体和布局。\r\n"
        L"- 启动后台检查 GitHub Release 新版本，可打开下载页、忽略本次更新或稍后提醒。\r\n"
        L"\r\n"
        L"v0.0.36 任务与分片并发拆分\r\n"
        L"- 新增“分片同时下载数”，独立控制每个任务内部同时下载的分片数。\r\n"
        L"- aria2 全局并发上限按“任务数 × 分片数”动态调整。\r\n"
        L"\r\n"
        L"v0.0.35 并发设置修复\r\n"
        L"- 修复“修改同时下载数无效”等数字输入设置不生效的问题，修改后立即触发队列调度。\r\n"
        L"- “关于”窗口补充 GitHub 仓库地址。\r\n"
        L"\r\n"
        L"v0.0.34 重制版首个公开版本\r\n"
        L"- 对齐原版核心功能：批量队列、主列表/媒体列表、AES-128、分片下载、FFmpeg 合并、\r\n"
        L"  HTTP 接口、32 位插件宿主、配置/备份兼容。\r\n";
}

void MainWindow::ShowUpdateLogDialog() {
    std::wstring text = BuiltinUpdateLogText();
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = UpdateLogDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"M3U8UpdateLogWindow";
        RegisterClassExW(&wc);
        registered = true;
    }
    UINT dpi = GetLayoutDpiForWindowCompat(hwnd_);
    HFONT dlgFont = CreateDpiFont(10, dpi);
    int clientW = ScaleForDpi(520, dpi), clientH = ScaleForDpi(400, dpi);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT wr{ 0, 0, clientW, clientH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    int wndW = wr.right - wr.left;
    int wndH = wr.bottom - wr.top;
    RECT pr{}; GetWindowRect(hwnd_, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;
    UpdateLogDlgCtx ctx;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"M3U8UpdateLogWindow", L"更新日志",
        style, x, y, wndW, wndH, hwnd_, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) { if (dlgFont) DeleteObject(dlgFont); return; }
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
        ScaleForDpi(12, dpi), ScaleForDpi(12, dpi), clientW - ScaleForDpi(24, dpi), clientH - ScaleForDpi(96, dpi), dlg, (HMENU)1300, nullptr, nullptr);
    // “更多更新”单独一行并铺满宽度，SysLink 点击后由 WM_NOTIFY 调用默认浏览器跳转。
    std::wstring moreText = std::wstring(L"更多更新请前往：<a href=\"") + kRepoUrl + L"\">" + kRepoUrl + L"</a>";
    HWND link = CreateWindowExW(0, L"SysLink", moreText.c_str(), WS_CHILD | WS_VISIBLE,
        ScaleForDpi(14, dpi), clientH - ScaleForDpi(76, dpi), clientW - ScaleForDpi(24, dpi), ScaleForDpi(24, dpi),
        dlg, (HMENU)1301, nullptr, nullptr);
    HWND close = CreateWindowExW(0, L"BUTTON", L"关闭",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        (clientW - ScaleForDpi(88, dpi)) / 2, clientH - ScaleForDpi(12 + 32, dpi),
        ScaleForDpi(88, dpi), ScaleForDpi(32, dpi), dlg, (HMENU)IDCANCEL, nullptr, nullptr);
    for (HWND c : { edit, link, close }) SendMessageW(c, WM_SETFONT, (WPARAM)dlgFont, TRUE);
    std::wstring editText;
    editText.reserve(text.size() + 2);
    for (wchar_t c : text) {
        if (c == L'\n' && (editText.empty() || editText.back() != L'\r')) editText.push_back(L'\r');
        editText.push_back(c);
    }
    SetWindowTextW(edit, editText.c_str());
    SendMessageW(edit, EM_SETSEL, 0, 0);
    EnableWindow(hwnd_, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(edit);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (dlgFont) DeleteObject(dlgFont);
    EnableWindow(hwnd_, TRUE);
    SetForegroundWindow(hwnd_);
}

void MainWindow::SetStartupUpdateStatus(const std::wstring& status) {
    const std::wstring placeholder = L"[更新提醒] 正在检查更新...";
    size_t p = startupLog_.find(placeholder);
    if (p == std::wstring::npos) return;
    startupLog_.replace(p, placeholder.size(), L"[更新提醒] " + status);
    if (startupLogVisible_ && !detailTask_) RefreshTaskLog();
}

void MainWindow::StartUpdateCheck(bool manual) {
    if (updateCheckInProgress_) {
        if (manual) MessageBoxW(hwnd_, L"正在检查更新，请稍候。", L"检查更新", MB_OK | MB_ICONINFORMATION);
        return;
    }
    updateCheckInProgress_ = true;
    auto* ctx = new UpdateThreadContext();
    ctx->hwnd = hwnd_;
    ctx->manual = manual;
    HANDLE thread = CreateThread(nullptr, 0, UpdateCheckThreadProc, ctx, 0, nullptr);
    if (!thread) {
        delete ctx;
        updateCheckInProgress_ = false;
        if (manual) MessageBoxW(hwnd_, L"无法启动更新检查线程。", L"检查更新", MB_OK | MB_ICONWARNING);
        return;
    }
    CloseHandle(thread);
}

void MainWindow::HandleUpdateCheckResult(bool success, bool manual, const std::wstring& latestTag,
    const std::wstring& releaseUrl, const std::wstring& notes, const std::wstring& error) {
    if (!success) {
        SetStartupUpdateStatus(L"检查失败");
        if (manual) {
            std::wstring text = L"检查更新失败：\r\n" + (error.empty() ? std::wstring(L"网络请求失败") : error);
            MessageBoxW(hwnd_, text.c_str(), L"检查更新", MB_OK | MB_ICONWARNING);
        }
        return;
    }

    const std::wstring tag = TrimW(latestTag);
    if (CompareVersions(tag, AppVersion()) <= 0) {
        SetStartupUpdateStatus(L"当前已是最新版本");
        if (manual) {
            std::wstring text = L"当前已是最新版本：\r\n" + VersionString();
            MessageBoxW(hwnd_, text.c_str(), L"检查更新", MB_OK | MB_ICONINFORMATION);
        }
        return;
    }

    const std::wstring displayTag = DisplayVersionTag(tag);
    SetStartupUpdateStatus(L"发现新版本 " + displayTag);
    if (!manual && ToLowerW(ReadIgnoredUpdateTag()) == ToLowerW(tag)) {
        SetStartupUpdateStatus(L"已忽略 " + displayTag);
        return;
    }
    ShowUpdateAvailableDialog(tag, releaseUrl, notes);
}

void MainWindow::ShowUpdateAvailableDialog(const std::wstring& latestTag, const std::wstring& releaseUrl,
    const std::wstring& notes) {
    const std::wstring displayTag = DisplayVersionTag(latestTag);
    const std::wstring mainInstruction = L"发现新版本 " + displayTag;
    std::wstring content = L"当前版本：" + VersionString()
        + L"\r\n最新版本：" + displayTag;
    if (!notes.empty()) content += L"\r\n\r\n更新内容：\r\n" + notes;
    content += L"\r\n\r\n选择“忽略本次更新”后，同一版本不再提示；更高版本仍会提示。";

    TASKDIALOG_BUTTON buttons[] = {
        { 1001, L"打开下载页" },
        { 1002, L"忽略本次更新" },
        { 1003, L"稍后提醒" }
    };
    TASKDIALOGCONFIG cfg{};
    cfg.cbSize = sizeof(cfg);
    cfg.hwndParent = hwnd_;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
    cfg.pszWindowTitle = L"检查更新";
    cfg.pszMainIcon = TD_INFORMATION_ICON;
    cfg.pszMainInstruction = mainInstruction.c_str();
    cfg.pszContent = content.c_str();
    cfg.cButtons = 3;
    cfg.pButtons = buttons;
    cfg.nDefaultButton = 1001;

    int button = 0;
    HRESULT hr = TaskDialogIndirect(&cfg, &button, nullptr, nullptr);
    if (FAILED(hr)) {
        // 旧系统或 TaskDialog 不可用时退回标准消息框：是=打开，否=忽略，取消=稍后。
        std::wstring fallback = content + L"\r\n\r\n是：打开下载页\r\n否：忽略本次更新\r\n取消：稍后提醒";
        int r = MessageBoxW(hwnd_, fallback.c_str(), L"发现新版本", MB_YESNOCANCEL | MB_ICONINFORMATION);
        if (r == IDYES) OpenReleasePage(hwnd_, releaseUrl);
        else if (r == IDNO) SaveIgnoredUpdateTag(latestTag);
        return;
    }

    if (button == 1001) {
        OpenReleasePage(hwnd_, releaseUrl);
    } else if (button == 1002) {
        SaveIgnoredUpdateTag(latestTag);
        SetStartupUpdateStatus(L"已忽略 " + displayTag);
    }
}

void MainWindow::LoadPlugins() {
    PluginBridge& bridge = PluginBridge::Inst();
    if (!bridge.Start()) {
        std::wstring err = bridge.LastError();
        if (!bridge.HostFound()) {
            Logger::Inst().Line(L"未找到 plugin_host.exe，插件功能不可用（插件宿主需与主程序同目录）");
        } else {
            Logger::Inst().Error(L"插件加载失败：" + (err.empty() ? L"未知原因" : err));
        }
        return;
    }
    auto items = bridge.Items();
    for (size_t idx = 0; idx < items.size(); ++idx) {
        auto& it = items[idx];
        std::wstring line = L"插件已加载：" + it.name;
        if (!it.desc.empty()) line += L"（" + it.desc + L"）";
        Logger::Inst().Line(line);
        if (!it.keywords.empty()) {
            std::wstring kw;
            for (size_t i = 0; i < it.keywords.size(); ++i) {
                if (i) kw += L", ";
                kw += it.keywords[i];
            }
            Logger::Inst().Line(L"插件接管关键词：" + kw);
        }
        if (bridge.HasEvent((int)idx, L"menu")) {
            if (it.api2) Logger::Inst().Line(L"插件已注册菜单（原生接口）：" + it.name);
            else Logger::Inst().Line(L"插件包含菜单项（旧版易语言增强接口未复刻，菜单未注册）：" + it.name);
        }
    }
}
void MainWindow::UnloadPlugins() {
    PluginBridge::Inst().Stop();
}
struct PluginDlgCtx {
    MainWindow* owner = nullptr;
    HWND hwnd = nullptr;
    bool done = false;
};

static std::wstring PluginBaseName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

LRESULT CALLBACK MainWindow::PluginDlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto ctx = (PluginDlgCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        ctx = (PluginDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)ctx);
        ctx->hwnd = h;
        return DefWindowProcW(h, msg, wp, lp);
    }
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            if (ctx) { ctx->done = true; DestroyWindow(h); }
            return 0;
        }
        if (LOWORD(wp) == 1201 && ctx && ctx->owner) {
            ctx->owner->UnloadPlugins();
            ctx->owner->LoadPlugins();
            ctx->owner->PopulatePluginDialog(h);
            Logger::Inst().Line(L"插件列表已重新加载");
            return 0;
        }
        if (LOWORD(wp) == 1202 && ctx && ctx->owner) {
            std::wstring dir = JoinPath(GetExeDir(), L"plugin");
            EnsureDir(dir);
            ShellExecuteW(h, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        if (LOWORD(wp) == 1204 && ctx && ctx->owner) {
            ctx->owner->ShowPluginMenu(h);
            return 0;
        }
        break;
    case WM_NOTIFY: {
        auto hdr = (LPNMHDR)lp;
        if (hdr && hdr->idFrom == 1200 && hdr->code == LVN_ITEMCHANGED && ctx && ctx->owner) {
            ctx->owner->UpdatePluginInfo(h);
        }
        break;
    }
    case WM_CLOSE:
        if (ctx) { ctx->done = true; DestroyWindow(h); }
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void MainWindow::PopulatePluginDialog(HWND dlg) {
    HWND list = GetDlgItem(dlg, 1200);
    if (!list) return;
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    auto items = PluginBridge::Inst().Items();
    if (items.empty()) {
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = 0;
        item.pszText = const_cast<wchar_t*>(L"（未加载插件）");
        ListView_InsertItem(list, &item);
    } else {
        for (size_t i = 0; i < items.size(); ++i) {
            auto& p = items[i];
            std::wstring name = p.name;
            std::wstring ext = p.file;
            size_t dot = ext.find_last_of(L'.');
            if (dot != std::wstring::npos) name += ext.substr(dot);
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = (int)i;
            item.pszText = const_cast<wchar_t*>(name.c_str());
            ListView_InsertItem(list, &item);
        }
        ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    UpdatePluginInfo(dlg);
}

void MainWindow::UpdatePluginInfo(HWND dlg) {
    HWND list = GetDlgItem(dlg, 1200);
    HWND info = GetDlgItem(dlg, 1203);
    if (!list || !info) return;
    int sel = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    auto items = PluginBridge::Inst().Items();
    if (sel < 0 || sel >= (int)items.size()) {
        std::wstring text = L"插件目录为空，或选中的行没有对应插件。\r\n\r\n";
        if (!PluginBridge::Inst().HostFound()) {
            text += L"未找到 plugin_host.exe：插件宿主必须与主程序放在同一目录，否则无法加载 32 位 .dxy 插件。";
        } else if (!PluginBridge::Inst().Running()) {
            text += L"插件宿主未运行：" + PluginBridge::Inst().LastError();
        } else {
            text += L"把 .dxy 插件放入 plugin 目录后点“重载”。";
        }
        SetWindowTextW(info, text.c_str());
        return;
    }
    auto& p = items[sel];
    std::wstring text = L"文件：" + PluginBaseName(p.file) + L"\r\n";
    text += L"说明：" + std::wstring(p.desc.empty() ? L"（无）" : p.desc) + L"\r\n";
    text += L"接管关键词：";
    if (p.keywords.empty()) text += L"（未设置）";
    else {
        for (size_t i = 0; i < p.keywords.size(); ++i) {
            if (i) text += L", ";
            text += p.keywords[i];
        }
    }
    text += L"\r\n订阅事件：";
    if (p.auth.empty()) text += L"（无）";
    else {
        for (size_t i = 0; i < p.auth.size(); ++i) {
            if (i) text += L", ";
            text += p.auth[i];
        }
    }
    text += L"\r\n状态：" + std::wstring(p.started ? L"已初始化" : L"未启用") + L"\r\n";
    text += L"增强接口：" + std::wstring(p.api2 ? L"原生接口 v2" : L"旧版易语言接口（未复刻）") + L"\r\n";
    text += L"调用统计：接管 " + std::to_wstring(p.takeovers) + L" 次，分片/KEY 改写 " + std::to_wstring(p.rewrites) +
        L" 次，插件解密 " + std::to_wstring(p.decrypts) + L" 次\r\n";
    if (!p.api2 && !p.auth.empty()) {
        for (auto& a : p.auth) {
            if (a == L"menu" || a == L"option") {
                text += L"\r\n旧版插件菜单依赖易语言对象/虚表，重制版不再加载其菜单。";
                break;
            }
        }
    }
    SetWindowTextW(info, text.c_str());
}

void MainWindow::ShowPluginMenu(HWND dlg) {
    auto menus = PluginBridge::Inst().Menus();
    HWND list = GetDlgItem(dlg, 1200);
    int sel = list ? ListView_GetNextItem(list, -1, LVNI_SELECTED) : -1;
    if (sel >= 0) {
        std::vector<PluginMenuEntry> filtered;
        for (auto& m : menus) if (m.plugin == sel) filtered.push_back(m);
        menus.swap(filtered);
    }
    if (menus.empty()) {
        MessageBoxW(dlg, L"当前插件不包含菜单", L"插件菜单", MB_OK | MB_ICONINFORMATION);
        return;
    }
    pluginMenuPopup_ = menus;
    HMENU popup = CreatePopupMenu();
    for (size_t i = 0; i < menus.size(); ++i) {
        std::wstring label = menus[i].text;
        if (label.empty()) label = L"菜单项 " + std::to_wstring(menus[i].id);
        AppendMenuW(popup, MF_STRING, 2000 + i, label.c_str());
    }
    POINT pt{};
    GetCursorPos(&pt);
    int cmd = (int)TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, dlg, nullptr);
    DestroyMenu(popup);
    if (cmd >= 2000) {
        size_t idx = (size_t)(cmd - 2000);
        if (idx < pluginMenuPopup_.size()) {
            auto& m = pluginMenuPopup_[idx];
            if (!PluginBridge::Inst().InvokeMenu(m.plugin, m.id)) {
                MessageBoxW(dlg, L"插件菜单执行失败", L"插件菜单", MB_OK | MB_ICONWARNING);
            }
        }
    }
    pluginMenuPopup_.clear();
}

void MainWindow::ShowPluginDialog() {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PluginDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = kPluginClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    UINT dpi = GetLayoutDpiForWindowCompat(hwnd_);
    HFONT pluginFont = CreateDpiFont(9, dpi);
    std::wstring dir = JoinPath(GetExeDir(), L"plugin");
    EnsureDir(dir);
    // 原版插件窗口为 250×401、标题“插件列表”，上方菜单、下方插件信息。
    // 客户区取 244×367，加上 WS_CAPTION/边框后外框约 250×401。
    int clientW = ScaleForDpi(244, dpi), clientH = ScaleForDpi(367, dpi);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT wr{ 0, 0, clientW, clientH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    int wndW = wr.right - wr.left;
    int wndH = wr.bottom - wr.top;
    RECT pr{}; GetWindowRect(hwnd_, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;
    PluginDlgCtx ctx;
    ctx.owner = this;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kPluginClass, L"插件列表", style, x, y, wndW, wndH, hwnd_, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) { if (pluginFont) DeleteObject(pluginFont); return; }

    HWND hMenu = CreateWindowExW(0, L"BUTTON", L"菜单", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        ScaleForDpi(8, dpi), ScaleForDpi(8, dpi), clientW - ScaleForDpi(16, dpi), ScaleForDpi(24, dpi), dlg, (HMENU)1204, nullptr, nullptr);
    HWND hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        ScaleForDpi(8, dpi), ScaleForDpi(38, dpi), clientW - ScaleForDpi(16, dpi), ScaleForDpi(150, dpi), dlg, (HMENU)1200, nullptr, nullptr);
    HWND hInfoLabel = CreateWindowExW(0, L"STATIC", L"插件信息", WS_CHILD | WS_VISIBLE,
        ScaleForDpi(8, dpi), ScaleForDpi(194, dpi), clientW - ScaleForDpi(16, dpi), ScaleForDpi(16, dpi), dlg, nullptr, nullptr, nullptr);
    HWND hInfo = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
        ScaleForDpi(8, dpi), ScaleForDpi(212, dpi), clientW - ScaleForDpi(16, dpi), ScaleForDpi(110, dpi), dlg, (HMENU)1203, nullptr, nullptr);
    HWND hReload = CreateWindowExW(0, L"BUTTON", L"重载", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        ScaleForDpi(8, dpi), clientH - ScaleForDpi(32, dpi), ScaleForDpi(62, dpi), ScaleForDpi(24, dpi), dlg, (HMENU)1201, nullptr, nullptr);
    HWND hOpen = CreateWindowExW(0, L"BUTTON", L"目录", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        ScaleForDpi(78, dpi), clientH - ScaleForDpi(32, dpi), ScaleForDpi(62, dpi), ScaleForDpi(24, dpi), dlg, (HMENU)1202, nullptr, nullptr);
    HWND hClose = CreateWindowExW(0, L"BUTTON", L"关闭", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        ScaleForDpi(148, dpi), clientH - ScaleForDpi(32, dpi), clientW - ScaleForDpi(156, dpi), ScaleForDpi(24, dpi), dlg, (HMENU)IDCANCEL, nullptr, nullptr);
    for (HWND c : { hMenu, hList, hInfoLabel, hInfo, hReload, hOpen, hClose }) {
        SendMessageW(c, WM_SETFONT, (WPARAM)pluginFont, TRUE);
    }
    ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    col.pszText = const_cast<wchar_t*>(L"插件列表");
    col.cx = clientW - ScaleForDpi(22, dpi);
    col.iSubItem = 0;
    ListView_InsertColumn(hList, 0, &col);
    PopulatePluginDialog(dlg);
    EnableWindow(hwnd_, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(hList);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (pluginFont) DeleteObject(pluginFont);
    EnableWindow(hwnd_, TRUE);
    SetForegroundWindow(hwnd_);
}
void MainWindow::ShowHeadersDialog() {
    if (ShowHeadersEditorDialog(hwnd_, inst_, font_, customHeaders_, keepHeaderContent_, headerPresets_)) {
        RebuildTaskOptions();
        Logger::Inst().Line(L"自定义协议头已更新（" + std::to_wstring(headerPresets_.size()) + L" 个预设）");
    }
}
void MainWindow::ShowProxyDialog() {
    std::wstring v = proxy_;
    if (!ShowProxySettingsDialog(hwnd_, inst_, font_, v)) return;
    proxy_ = TrimW(v);
    SetHttpProxy(proxy_);
    Logger::Inst().Line(L"代理已设置：" + (proxy_.empty() ? L"不使用代理" : proxy_));
}
struct PostDlgCtx {
    bool done = false;
    bool ok = false;
    bool onlyAfter = false;
    std::wstring command;
};

static const int kPostEdit = 100;
static const int kPostOnly = 200;
static const int kPostSave = 170;
static const int kPostBaseBtn = 130;
static const wchar_t* kPostClass = L"M3U8PostConfigWindow";

static void WakePostDialogThread() {
    // 保存/关闭后 DestroyWindow 不一定产生新的队列消息；主动投递一条线程消息，
    // 让 ShowPostProcessDialog 的模态循环能立刻重新检查 ctx.done 并退出。
    PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
}

static LRESULT CALLBACK PostDlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    PostDlgCtx* ctx = (PostDlgCtx*)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (ctx) {
            auto save = [&]() {
                HWND edit = GetDlgItem(dlg, kPostEdit);
                ctx->command = GetWindowTextStr(edit);
                ctx->onlyAfter = (SendMessageW(GetDlgItem(dlg, kPostOnly), BM_GETCHECK, 0, 0) == BST_CHECKED);
                ctx->ok = true;
                ctx->done = true;
                DestroyWindow(dlg);
                WakePostDialogThread();
            };
            if (id == IDCANCEL) {
                ctx->done = true;
                DestroyWindow(dlg);
                WakePostDialogThread();
                return 0;
            }
            if (id == IDOK) { save(); return 0; }
            if (HIWORD(wp) == BN_CLICKED) {
                if (id >= kPostBaseBtn && id <= kPostBaseBtn + 5) {
                    static const wchar_t* tokens[6] = { L"{basepath}", L"{kid}", L"{key}", L"{filepath}", L"{outpath}", L"{filename}" };
                    HWND edit = GetDlgItem(dlg, kPostEdit);
                    std::wstring text = GetWindowTextStr(edit);
                    std::wstring token = tokens[id - kPostBaseBtn];
                    if (!text.empty() && text.back() != L' ' && text.back() != L'\t') text += L" ";
                    text += token;
                    SetWindowTextW(edit, text.c_str());
                    SendMessageW(edit, EM_SETSEL, (WPARAM)text.size(), (LPARAM)text.size());
                    SetFocus(edit);
                    return 0;
                }
                if (id == kPostSave) { save(); return 0; }
            }
        }
        break;
    }
    case WM_CLOSE:
        if (ctx) ctx->done = true;
        DestroyWindow(dlg);
        WakePostDialogThread();
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && ctx) {
            ctx->done = true;
            DestroyWindow(dlg);
            WakePostDialogThread();
            return 0;
        }
        break;
    case WM_DESTROY:
        return 0;
    }
    return DefWindowProcW(dlg, msg, wp, lp);
}

void MainWindow::ShowPostProcessDialog() {
    PostDlgCtx ctx;
    ctx.command = opts_.postCommand;
    ctx.onlyAfter = postOnlyAfterAll_;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PostDlgProc;
    wc.hInstance = inst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kPostClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    DWORD exStyle = WS_EX_DLGMODALFRAME;
    UINT dpi = GetLayoutDpiForWindowCompat(hwnd_);
    auto S = [&](int v) { return ScaleForDpi(v, dpi); };
    RECT rc{ 0, 0, S(488), S(196) };
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    RECT owner{};
    if (hwnd_) GetWindowRect(hwnd_, &owner);
    int x = owner.left + ((owner.right - owner.left) - w) / 2;
    int y = owner.top + ((owner.bottom - owner.top) - h) / 2;
    HWND dlg = CreateWindowExW(exStyle, kPostClass, L"后置处理配置", style,
        x, y, w, h, hwnd_, nullptr, inst_, &ctx);
    if (!dlg) return;

    HFONT font = font_;
    auto mkText = [&](const wchar_t* cls, const wchar_t* text, DWORD st, int cx, int cy, int cw, int ch, int id) {
        HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | st, S(cx), S(cy), S(cw), S(ch), dlg, (HMENU)(INT_PTR)id, inst_, nullptr);
        if (font) SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
        return c;
    };

    mkText(L"STATIC", L"命令：", SS_LEFT, 10, 16, 46, 20, 110);
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", ctx.command.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(58), S(10), S(418), S(26), dlg, (HMENU)kPostEdit, inst_, nullptr);
    if (font) SendMessageW(edit, WM_SETFONT, (WPARAM)font, TRUE);

    mkText(L"BUTTON", L"预设替换", BS_GROUPBOX, 8, 42, 472, 74, 0);
    static const struct { const wchar_t* label; int x, w; } presets[6] = {
        { L"下载器目录", 14, 84 }, { L"KID", 104, 62 }, { L"KEY", 172, 62 },
        { L"文件路径", 240, 78 }, { L"OUT路径", 324, 78 }, { L"文件名", 408, 64 }
    };
    for (int i = 0; i < 6; ++i) {
        mkText(L"BUTTON", presets[i].label, WS_TABSTOP | BS_PUSHBUTTON,
            presets[i].x, 64, presets[i].w, 26, kPostBaseBtn + i);
    }

    mkText(L"STATIC", L"注：预设路径仅在末尾添加\\,无引号", SS_LEFT, 10, 126, 286, 20, 190);
    HWND chk = mkText(L"BUTTON", L"仅在完成全部任务后执行", WS_TABSTOP | BS_AUTOCHECKBOX,
        290, 123, 194, 24, kPostOnly);
    if (ctx.onlyAfter) SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
    mkText(L"BUTTON", L"保存", WS_TABSTOP | BS_DEFPUSHBUTTON, 390, 154, 86, 30, kPostSave);

    EnableWindow(hwnd_, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(edit);
    SendMessageW(edit, EM_SETSEL, 0, -1);

    MSG msg;
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(hwnd_, TRUE);
    SetForegroundWindow(hwnd_);
    if (ctx.ok) {
        opts_.postCommand = TrimW(ctx.command);
        postEnabled_ = !opts_.postCommand.empty();
        opts_.postEnabled = postEnabled_;
        postOnlyAfterAll_ = ctx.onlyAfter;
        opts_.postOnlyAfterAll = postOnlyAfterAll_;
        for (auto& q : queue_) q->SetPostConfig(postEnabled_, postOnlyAfterAll_, opts_.postCommand);
        Logger::Inst().Line(postEnabled_ ? L"后置处理已配置" : L"后置处理已关闭");
    }
}

LRESULT MainWindow::OnNotify(LPNMHDR hdr) {
    if (hdr->hwndFrom == hFrag_ && hdr->code == LVN_GETDISPINFOW) {
        auto pdi = (NMLVDISPINFOW*)hdr;
        int i = pdi->item.iItem;
        if (i < 0 || i >= (int)detailSegments_.size()) return 0;
        if (pdi->item.iSubItem == 0) pdi->item.pszText = const_cast<wchar_t*>(detailSegments_[i].name.c_str());
        else if (pdi->item.iSubItem == 1) {
            const std::wstring& st = detailSegments_[i].status;
            if (st == L"等待" || st == L"下载中" || st == L"完成" || (st == L"失败" && detailSegments_[i].progress > 0)) {
                pdi->item.pszText = const_cast<wchar_t*>(detailSegments_[i].pct.c_str());
            } else {
                pdi->item.pszText = const_cast<wchar_t*>(st.c_str());
            }
        }
        else pdi->item.pszText = const_cast<wchar_t*>(L"");
        return 0;
    }
    if ((hdr->hwndFrom == hQueue_ || hdr->hwndFrom == hFailQueue_) && hdr->code == LVN_GETINFOTIP) {
        auto p = (NMLVGETINFOTIP*)hdr;
        if (!p->pszText || p->cchTextMax <= 0 || p->iItem < 0) return 0;
        HWND list = hdr->hwndFrom;
        auto& vec = (list == hQueue_) ? queue_ : failed_;
        if (p->iItem >= (int)vec.size()) return 0;
        auto& t = vec[p->iItem];
        std::wstring tip = L"名称：" + t->Name() + L"\r\n链接：" + DisplayTaskUrl(t->Url());
        std::wstring state = t->Message();
        if (!state.empty()) tip += L"\r\n状态：" + state;
        tip += L"\r\n进度：" + std::to_wstring(t->Progress()) + L"%";
        if (t->Total() > 0) tip += L"（" + std::to_wstring(t->Completed()) + L"/" + std::to_wstring(t->Total()) + L" 分片）";
        if (t->State() == TaskState::Failed) tip += L"\r\n失败原因：" + t->Message();
        wcsncpy(p->pszText, tip.c_str(), (size_t)p->cchTextMax - 1);
        p->pszText[p->cchTextMax - 1] = L'\0';
        return 0;
    }
    if (hdr->hwndFrom == hQueue_ || hdr->hwndFrom == hFailQueue_) {
        HWND list = hdr->hwndFrom;
        if (hdr->code == LVN_ITEMCHANGED) {
            auto nv = (NMLISTVIEW*)hdr;
            if ((nv->uNewState & LVIS_SELECTED) && !(nv->uOldState & LVIS_SELECTED)) {
                selected_ = SelectedTask();
                RefreshDetail();
            }
            return 0;
        }
        if (hdr->code == NM_DBLCLK) {
            auto t = SelectedTask();
            if (!t) return 0;
            if (t->State() == TaskState::Waiting) StartTask(t);
            else if (t->State() == TaskState::Paused) t->Resume();
            else if (t->State() == TaskState::Failed) RetrySelected();
            else if (t->State() == TaskState::Done) {
                std::wstring p = t->FinalPath();
                std::wstring folder = p;
                size_t slash = folder.find_last_of(L"\\/");
                if (slash != std::wstring::npos) folder = folder.substr(0, slash);
                ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (t->IsActive()) {
                std::wstring p = t->TempDir();
                ShellExecuteW(hwnd_, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }
        if (hdr->code == NM_RCLICK) {
            POINT pt{}; GetCursorPos(&pt);
            POINT cp = pt; ScreenToClient(list, &cp);
            LVHITTESTINFO hti{};
            hti.pt = cp;
            int idx = ListView_HitTest(list, &hti);
            if (idx >= 0) {
                ListView_SetItemState(list, idx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                selected_ = SelectedTask();
            }
            if (idx >= 0 && selected_) ShowQueueContextMenu(list, pt);
            return 0;
        }
        if (hdr->code == NM_CUSTOMDRAW) {
            auto cd = (NMLVCUSTOMDRAW*)hdr;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYPOSTPAINT;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT) {
                RECT r{};
                int item = (int)cd->nmcd.dwItemSpec;
                if (ListView_GetItemRect(list, item, &r, LVIR_BOUNDS)) {
                    HBRUSH b = CreateSolidBrush(RGB(228, 228, 228));
                    RECT line{ r.left, r.bottom - 1, r.right, r.bottom };
                    FillRect(cd->nmcd.hdc, &line, b);
                    DeleteObject(b);
                }
                return CDRF_DODEFAULT;
            }
            return CDRF_DODEFAULT;
        }
    }
    return 0;
}
void MainWindow::ShowQueueContextMenu(HWND list, const POINT& pt) {
    if (!selected_) return;
    HMENU m = CreatePopupMenu();
    auto item = [&](UINT id, const std::wstring& text, bool enabled = true) {
        menuCheckedText_[id] = text;
        AppendMenuW(m, MF_OWNERDRAW | (enabled ? 0 : (MF_GRAYED | MF_DISABLED)), id, (LPTSTR)(INT_PTR)id);
    };
    if (list == hFailQueue_) {
        item(IDM_FAIL_REQUEUE, L"重新排入队列");
        item(IDM_FAIL_EXPORT_DETAIL, L"导出失败详情");
        item(IDM_FAIL_EXPORT_CONFIG, L"导出为配置");
        item(IDM_FAIL_COPYINFO, L"复制附加信息");
        item(IDM_FAIL_CLEAR, L"清空列表");
        item(IDM_QUEUE_DELETE, L"删除任务");
    } else {
        bool paused = selected_->IsPaused();
        bool canToggle = paused || selected_->State() == TaskState::Parsing || selected_->State() == TaskState::Downloading;
        // 合并/转码阶段会占用任务名生成输出文件，此阶段禁用重命名。
        bool canRename = selected_->State() != TaskState::Merging;
        item(IDM_QUEUE_PAUSE, paused ? L"继续" : L"暂停任务", canToggle);
        item(IDM_QUEUE_RENAME, L"重命名", canRename);
        item(IDM_QUEUE_DELETE, L"删除任务");
    }
    menuCompact_ = true;
    int cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, hwnd_, nullptr);
    menuCompact_ = false;
    DestroyMenu(m);
    if (!cmd || !selected_) return;

    if (cmd == IDM_QUEUE_PAUSE) {
        if (selected_->IsPaused()) {
            selected_->Resume();
            selected_->SetAutoStart(true);
            allPaused_ = false;
        } else {
            selected_->Pause();
        }
        PumpTasks();
        RefreshQueue();
        RefreshDetail();
        RefreshStatus();
        return;
    }
    if (cmd == IDM_QUEUE_RENAME) {
        auto t = selected_;
        if (!t || t->State() == TaskState::Merging) return;
        bool ok = false;
        std::wstring v = ShowInputDialog(hwnd_, L"重命名任务", L"任务名称：", t->Name(), false, &ok);
        if (!ok) return;
        v = TrimW(v);
        if (v.empty() || v == t->Name()) return;
        t->SetName(SanitizeFileName(v));
        SaveBackup();
        RefreshQueue();
        RefreshDetail();
        return;
    }
    if (cmd == IDM_QUEUE_DELETE) {
        DeleteSelected();
        return;
    }
    if (cmd == IDM_FAIL_COPYINFO) {
        CopyFailedInfo();
    } else if (cmd == IDM_FAIL_REQUEUE) {
        MoveFailedToQueue(selected_);
    } else if (cmd == IDM_FAIL_EXPORT_DETAIL) {
        ExportFailedDetail();
    } else if (cmd == IDM_FAIL_EXPORT_CONFIG) {
        ExportFailedConfig();
    } else if (cmd == IDM_FAIL_CLEAR) {
        ClearFailedQueue();
    }
}

static void SetClipboardText(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    if (mem) {
        wchar_t* p = (wchar_t*)GlobalLock(mem);
        if (p) wcscpy_s(p, text.size() + 1, text.c_str());
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    }
    CloseClipboard();
}

static bool LooksLikeUrlOrPath(const std::wstring& s) {
    if (s.empty()) return false;
    std::wstring t = ToLowerW(s);
    return t.rfind(L"http://", 0) == 0 || t.rfind(L"https://", 0) == 0 ||
           t.rfind(L"file://", 0) == 0 || t.rfind(L"\\\\", 0) == 0 ||
           (t.size() >= 3 && t[0] >= L'a' && t[0] <= L'z' && t[1] == L':' && (t[2] == L'\\' || t[2] == L'/')) ||
           t[0] == L'/';
}

static bool IsValidUtf8(const std::string& s) {
    if (s.empty()) return true;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), (int)s.size(), nullptr, 0) > 0;
}

static std::wstring DecodeConfigText(const std::vector<uint8_t>& bytes) {
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        return Utf8ToWide(std::string((const char*)bytes.data() + 3, bytes.size() - 3));
    if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
        std::wstring out((bytes.size() - 2) / 2, L'\0');
        memcpy(out.data(), bytes.data() + 2, out.size() * 2);
        return out;
    }
    if (bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
        std::wstring out((bytes.size() - 2) / 2, L'\0');
        for (size_t i = 0; i < out.size(); ++i)
            out[i] = (wchar_t)((bytes[2 + i * 2] << 8) | bytes[3 + i * 2]);
        return out;
    }
    std::string raw((const char*)bytes.data(), bytes.size());
    if (IsValidUtf8(raw)) {
        std::wstring w = Utf8ToWide(raw);
        if (!w.empty()) return w;
    }
    return GbkToWide(raw);
}

bool MainWindow::ImportConfigFile(const std::wstring& path) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes) || bytes.empty()) {
        MessageBoxW(hwnd_, L"配置文件为空或无法读取。", L"导入配置", MB_OK);
        return false;
    }
    std::wstring text = DecodeConfigText(bytes);
    std::vector<std::pair<std::wstring, std::wstring>> entries;
    for (auto& rawLine : SplitW(text, L'\n')) {
        std::wstring line = TrimW(rawLine);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        line = TrimW(line);
        if (line.empty() || line[0] == L'#') continue;

        std::wstring name, url;
        size_t comma = std::wstring::npos;
        // ERROR-pz / bakup format is "name,url"; also accept "url,name".
        size_t httpComma = line.find(L",http://");
        if (httpComma == std::wstring::npos) httpComma = line.find(L",https://");
        if (httpComma != std::wstring::npos) comma = httpComma;
        else comma = line.find(L',');
        if (comma == std::wstring::npos) {
            if (LooksLikeUrlOrPath(line)) { url = line; name = BaseNameForTask(url); }
            else continue;
        } else {
            std::wstring a = TrimW(line.substr(0, comma));
            std::wstring b = TrimW(line.substr(comma + 1));
            if (LooksLikeUrlOrPath(a) && !LooksLikeUrlOrPath(b)) { url = a; name = b; }
            else { name = a; url = b; }
            if (url.empty()) continue;
            if (name.empty()) name = BaseNameForTask(url);
        }
        if (url.empty()) continue;
        entries.emplace_back(name, url);
    }
    if (entries.empty()) {
        MessageBoxW(hwnd_, L"没有读取到有效的“名称,链接”配置行。", L"导入配置", MB_OK);
        return false;
    }
    // 批量导入：一次性建任务、一次写备份、一次刷新列表。
    // 老实现每行都 AddTask -> SaveBackup + RefreshQueue，长配置会被成百上千次全量刷新拖慢。
    TaskOptions o = opts_;
    if (o.headers.empty()) {
        std::vector<std::wstring> hs;
        for (auto& l : SplitW(customHeaders_, L'\n')) if (!TrimW(l).empty()) hs.push_back(TrimW(l));
        o.headers = hs;
    }
    int added = 0;
    for (auto& e : entries) {
        auto t = std::make_shared<DownloadTask>(nextId_++, e.first, e.second, o);
        AttachTaskCallback(t);
        t->SetAutoStart(false);
        queue_.push_back(t);
        selected_ = t;
        ++added;
    }
    SaveBackup();
    RefreshQueue();
    RefreshDetail();
    RefreshStatus();
    UpdateSlimScrolls();
    Logger::Inst().Line(L"已导入配置：" + std::to_wstring(added) + L" 个任务");
    return true;
}

void MainWindow::ExportFailedConfig() {
    std::wstring path = JoinPath(GetExeDir(), L"ERROR-pz.txt");
    std::string text;
    for (auto& t : failed_) text += WideToGbk(t->Name() + L"," + t->Url() + L"\r\n");
    if (text.empty()) {
        MessageBoxW(hwnd_, L"失败队列为空，没有可导出的配置。", L"导出为配置", MB_OK);
        return;
    }
    std::vector<uint8_t> bytes(text.begin(), text.end());
    if (!WriteFileBytes(path, bytes)) {
        MessageBoxW(hwnd_, L"写出失败，无法写入程序目录。", L"导出为配置", MB_OK);
        return;
    }
    Logger::Inst().Line(L"写出成功-" + path);
    MessageBoxW(hwnd_, (L"写出成功-\n" + path).c_str(), L"导出为配置", MB_OK);
}

void MainWindow::ExportFailedDetail() {
    std::wstring path = JoinPath(GetExeDir(), L"ERROR.txt");
    if (failed_.empty()) {
        MessageBoxW(hwnd_, L"失败队列为空，没有可导出的详情。", L"导出失败详情", MB_OK);
        return;
    }
    // 每条失败记录三行：链接、名称、失败原因。任务名为空时回退到 URL 文件名，
    // 避免长 URL 自带逗号（如 &time=0,66666）时看起来像“没有名称”。
    std::string text;
    for (auto& t : failed_) {
        std::wstring name = t->Name();
        if (name.empty()) name = BaseNameForTask(t->Url());
        std::wstring reason = t->Message();
        const std::wstring p1 = L"失败原因：";
        const std::wstring p2 = L"失败：";
        const std::wstring p3 = L"失败:";
        if (reason.rfind(p1, 0) == 0) reason = reason.substr(p1.size());
        else if (reason.rfind(p2, 0) == 0) reason = reason.substr(p2.size());
        else if (reason.rfind(p3, 0) == 0) reason = reason.substr(p3.size());
        if (reason.empty()) reason = L"未知";
        text += WideToUtf8(L"链接：" + t->Url() + L"\r\n");
        text += WideToUtf8(L"名称：" + name + L"\r\n");
        text += WideToUtf8(L"失败原因：" + reason + L"\r\n");
    }
    if (!WriteFileTextUtf8(path, text)) {
        MessageBoxW(hwnd_, L"写出失败，无法写入程序目录。", L"导出失败详情", MB_OK);
        return;
    }
    Logger::Inst().Line(L"写出成功-" + path);
    MessageBoxW(hwnd_, (L"写出成功-\n" + path).c_str(), L"导出失败详情", MB_OK);
}

void MainWindow::CopyFailedInfo() {
    if (!selected_) return;
    SetClipboardText(hwnd_, selected_->Url() + L"\r\n" + selected_->Message());
    Logger::Inst().Line(L"已复制附加信息");
}

void MainWindow::ClearFailedQueue() {
    for (auto& t : failed_) {
        std::wstring temp = t->TempDir();
        if (temp.empty()) temp = FindExistingTempDir(outputDir_.empty() ? JoinPath(GetExeDir(), L"output") : outputDir_, t->Name(), t->Id());
        if (!temp.empty()) DeleteDirRecursive(temp);
    }
    failed_.clear();
    selected_.reset();
    SaveBackup();
    RefreshQueue();
    RefreshDetail();
    RefreshStatus();
}

void MainWindow::OnDropFiles(HDROP drop) {
    UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; ++i) {
        wchar_t path[MAX_PATH * 2];
        if (!DragQueryFileW(drop, i, path, _countof(path))) continue;
        std::wstring p = path;
        DWORD attr = GetFileAttributesW(p.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            AddFolderTask(p);
            continue;
        }
        std::wstring lower = ToLowerW(p);
        // 16 字节文件优先按自定义 KEY 处理；原版会先询问，避免把 KEY 当配置导入。
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fad) &&
            fad.nFileSizeHigh == 0 && fad.nFileSizeLow == 16) {
            if (MessageBoxW(hwnd_, L"检测到该文件长度为16,是否将其设置为key?", L"设置KEY",
                MB_YESNO | MB_ICONQUESTION) == IDYES) {
                customKey_ = p;
                RebuildTaskOptions();
                Logger::Inst().Line(L"自定义KEY已设置：" + p);
                MessageBoxW(hwnd_, L"自定义KEY已设置", L"设置KEY", MB_OK | MB_ICONINFORMATION);
            }
            continue;
        }
        if (lower.size() >= 4 && lower.substr(lower.size() - 4) == L".txt") {
            ImportConfigFile(p);
            continue;
        }
        if (lower.find(L".m3u8") == std::wstring::npos && lower.find(L".m3u") == std::wstring::npos) continue;
        std::wstring name = BaseNameForTask(p);
        AddTask(name, p, opts_, false);
    }
    DragFinish(drop);
}
void MainWindow::OnHttpTask(HttpTask* t) {
    if (!t) return;
    RebuildTaskOptions();
    TaskOptions o = opts_;
    if (!t->outputDir.empty()) o.outputDir = t->outputDir;
    if (!t->headers.empty()) o.headers = t->headers;
    if (!t->customKey.empty()) o.customKey = t->customKey;
    if (t->ignoreFail) o.ignoreFailed = true;
    AddTask(t->name.empty() ? BaseNameForTask(t->url) : t->name, t->url, o, true);
    // HTTP / catcatch 提交视为“启动当前队列”：一并放行手工添加后仍停在
    // “等待中”的任务。否则 HTTP 任务单独执行完后，手工任务会一直不动。
    // 只标记等待任务，不强行恢复用户手动暂停的任务。
    for (auto& q : queue_) {
        if (q->State() == TaskState::Waiting && !q->IsAudioChild()) q->SetAutoStart(true);
    }
    PumpTasks();
    delete t;
}
std::string MainWindow::BuildInfoJson() {
    int active = 0;
    for (auto& t : queue_) if (t->IsActive()) active++;
    std::string j = "{\"ver\":148.0508,\"queueTotalReal\":" + std::to_string((int)queue_.size());
    j += ",\"queueTotal\":" + std::to_string((int)(queue_.size() + failed_.size()));
    j += ",\"failTotal\":" + std::to_string((int)failed_.size());
    j += ",\"executing\":{";
    bool first = true;
    for (auto& t : queue_) {
        if (!t->IsActive()) continue;
        if (!first) j += ",";
        first = false;
        j += "\"" + std::to_string(t->Id()) + "\":\"" + WideToUtf8(JsonEscapeW(t->Name() + L" " + std::to_wstring(t->Progress()) + L"%")) + "\"";
    }
    j += "}}";
    return j;
}
void MainWindow::MoveFailedToQueue(const std::shared_ptr<DownloadTask>& t) {
    auto it = std::find(failed_.begin(), failed_.end(), t);
    if (it == failed_.end()) return;
    failed_.erase(it);
    queue_.push_back(t);
    selected_ = t;
    // 重新入队先清掉上一次的 Failed 状态和旧失败信息，转为“等待中”，
    // 之后再交给调度器启动，避免被 OnTimer 当成“刚失败的任务”又移回失败队列（秒失败）。
    t->PrepareRerun();
    // 走统一启动入口：并发槽位、全部暂停、手动选码流和日志分段都由 StartTask 处理，
    // 直接 Start() 会绕过并发限制，任务可能在解析阶段被让位后停在暂停态。
    StartTask(t);
    SaveBackup();
    RefreshQueue();
    RefreshDetail();
}
static std::wstring FindExistingTempDir(const std::wstring& outDir, const std::wstring& taskName, int taskId) {
    if (outDir.empty() || taskId <= 0) return L"";
    std::wstring prefix = L".tmp_" + SanitizeFileName(taskName) + L"_" + std::to_wstring(taskId) + L"_";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(JoinPath(outDir, L".tmp_*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return L"";
    std::wstring found;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (_wcsnicmp(fd.cFileName, prefix.c_str(), (int)prefix.size()) == 0) {
            found = JoinPath(outDir, fd.cFileName);
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

void MainWindow::DeleteSelected() {
    if (!selected_) return;
    std::wstring temp = selected_->TempDir();
    if (temp.empty()) temp = FindExistingTempDir(outputDir_.empty() ? JoinPath(GetExeDir(), L"output") : outputDir_, selected_->Name(), selected_->Id());
    bool active = selected_->IsActive();
    if (active) selected_->Cancel();
    auto remove = [&](std::vector<std::shared_ptr<DownloadTask>>& v) {
        auto it = std::find(v.begin(), v.end(), selected_);
        if (it != v.end()) v.erase(it);
    };
    remove(queue_);
    remove(failed_);
    if (!temp.empty()) {
        if (active) {
            retired_.push_back(selected_);
            pendingCleanup_.push_back(temp);
        } else {
            DeleteDirRecursive(temp);
        }
    }
    retainLog_ = true;
    selected_.reset();
    SaveBackup();
    RefreshQueue();
    RefreshDetail();
}
void MainWindow::RetrySelected() {
    auto t = SelectedTask();
    if (!t) return;
    if (t->State() == TaskState::Failed) MoveFailedToQueue(t);
    else StartTask(t);
}
void MainWindow::ShowMergeAssistant() {
    ShowMergeAssistantDialog(hwnd_, font_);
}

// ---------------- modal input dialog ----------------
struct InputCtx {
    HWND hwnd = nullptr;
    HWND edit = nullptr;
    std::wstring result;
    bool multiline = false;
    bool done = false;
    bool ok = false;
};
static LRESULT CALLBACK InputProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto ctx = (InputCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        ctx = (InputCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)ctx);
        ctx->hwnd = h;
    }
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            if (ctx) {
                // 在编辑框仍存活时先取值，避免窗口销毁顺序影响结果。
                ctx->result = GetWindowTextStr(ctx->edit);
                ctx->ok = true;
                ctx->done = true;
            }
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            if (ctx) { ctx->ok = false; ctx->done = true; }
            return 0;
        }
        break;
    case WM_CLOSE:
        if (ctx) { ctx->done = true; ctx->ok = false; }
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static std::wstring ShowInputDialog(HWND parent, const wchar_t* title, const wchar_t* label, const std::wstring& initial, bool multiline, bool* okOut) {
    if (okOut) *okOut = false;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = InputProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = kInputClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    UINT dpi = GetLayoutDpiForWindowCompat(parent);
    HFONT dialogFont = CreateDpiFont(10, dpi);
    InputCtx ctx;
    ctx.multiline = multiline;
    int w = ScaleForDpi(500, dpi);
    HDC screen = GetDC(nullptr);
    HGDIOBJ oldFont = nullptr;
    if (screen) oldFont = SelectObject(screen, dialogFont);
    RECT lr{ 0, 0, w - ScaleForDpi(24, dpi), 0 };
    if (screen) DrawTextW(screen, label, -1, &lr, DT_CALCRECT | DT_WORDBREAK);
    if (screen) {
        SelectObject(screen, oldFont);
        ReleaseDC(nullptr, screen);
    }
    int labelH = std::max(ScaleForDpi(20, dpi), (int)lr.bottom);
    int editY = ScaleForDpi(10, dpi) + labelH + ScaleForDpi(10, dpi);
    int editH = multiline ? ScaleForDpi(150, dpi) : ScaleForDpi(26, dpi);
    int buttonH = ScaleForDpi(28, dpi);
    int clientH = editY + editH + ScaleForDpi(14, dpi) + buttonH + ScaleForDpi(14, dpi);
    int buttonY = editY + editH + ScaleForDpi(14, dpi);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT wr{ 0, 0, w, clientH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    int wndW = wr.right - wr.left;
    int wndH = wr.bottom - wr.top;
    RECT pr{}; GetWindowRect(parent, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kInputClass, title, style, x, y, wndW, wndH, parent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) { if (dialogFont) DeleteObject(dialogFont); return initial; }
    HWND lab = CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE | SS_LEFT,
        ScaleForDpi(12, dpi), ScaleForDpi(10, dpi), w - ScaleForDpi(24, dpi), labelH, dlg, nullptr, nullptr, nullptr);
    ctx.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initial.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | (multiline ? (ES_MULTILINE | ES_WANTRETURN | WS_VSCROLL | ES_AUTOVSCROLL) : ES_AUTOHSCROLL),
        ScaleForDpi(12, dpi), editY, w - ScaleForDpi(24, dpi), editH, dlg, (HMENU)100, nullptr, nullptr);
    HWND ok = CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        w - ScaleForDpi(170, dpi), buttonY, ScaleForDpi(72, dpi), buttonH, dlg, (HMENU)IDOK, nullptr, nullptr);
    HWND cancel = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        w - ScaleForDpi(90, dpi), buttonY, ScaleForDpi(72, dpi), buttonH, dlg, (HMENU)IDCANCEL, nullptr, nullptr);
    for (HWND c : { lab, ctx.edit, ok, cancel }) SendMessageW(c, WM_SETFONT, (WPARAM)dialogFont, TRUE);
    EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(ctx.edit);
    SendMessageW(ctx.edit, EM_SETSEL, 0, -1);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    std::wstring result = ctx.result;
    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (dialogFont) DeleteObject(dialogFont);
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    if (okOut) *okOut = ctx.ok;
    return result;
}







// ---------------- 手动选择码流 ----------------
struct VariantDlgCtx {
    HWND hwnd = nullptr;
    HWND list = nullptr;
    bool done = false;
    bool ok = false;
    int sel = -1;
};

static const wchar_t* kVariantClass = L"M3U8RewriteVariantDialog";

static LRESULT CALLBACK VariantDlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto ctx = (VariantDlgCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        ctx = (VariantDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)ctx);
        ctx->hwnd = h;
    }
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDOK && ctx) {
            int sel = (int)SendMessageW(ctx->list, LB_GETCURSEL, 0, 0);
            if (sel == LB_ERR) {
                MessageBoxW(h, L"没有选中任何流", L"选择码流", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            ctx->sel = sel;
            ctx->ok = true;
            ctx->done = true;
            DestroyWindow(h);
            return 0;
        }
        if (id == IDCANCEL && ctx) {
            if (MessageBoxW(h, L"确认放弃选择？", L"选择码流", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
            ctx->ok = false;
            ctx->done = true;
            DestroyWindow(h);
            return 0;
        }
        if (ctx && HIWORD(wp) == LBN_DBLCLK) {
            int sel = (int)SendMessageW(ctx->list, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                ctx->sel = sel;
                ctx->ok = true;
                ctx->done = true;
                DestroyWindow(h);
            }
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (ctx) {
            if (MessageBoxW(h, L"确认放弃选择？", L"选择码流", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
            ctx->done = true;
            ctx->ok = false;
        }
        DestroyWindow(h);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static std::wstring VariantLabel(const M3U8Variant& v, int index) {
    std::wstring line = std::to_wstring(index + 1) + L".  ";
    line += v.resolution.empty() ? L"未知分辨率" : v.resolution;
    line += L"    ";
    line += v.bandwidth > 0 ? std::to_wstring(v.bandwidth / 1000) + L" kbps" : L"未知带宽";
    if (!v.codecs.empty()) line += L"    " + v.codecs;
    return line;
}

static int ShowVariantDialog(HWND parent, HFONT font, const std::wstring& name, const std::vector<M3U8Variant>& variants) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = VariantDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = kVariantClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    VariantDlgCtx ctx;
    UINT dpi = GetLayoutDpiForWindowCompat(parent);
    int w = ScaleForDpi(560, dpi);
    int clientH = ScaleForDpi(356, dpi);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT wr{ 0, 0, w, clientH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    int wndW = wr.right - wr.left, wndH = wr.bottom - wr.top;
    RECT pr{};
    if (parent) GetWindowRect(parent, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;
    std::wstring title = L"选择码流 - " + name;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kVariantClass, title.c_str(), style,
        x, y, wndW, wndH, parent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) return -1;
    HWND lab = CreateWindowExW(0, L"STATIC", L"检测到多码流，请选择要下载的码流：",
        WS_CHILD | WS_VISIBLE | SS_LEFT, ScaleForDpi(14, dpi), ScaleForDpi(12, dpi),
        w - ScaleForDpi(28, dpi), ScaleForDpi(20, dpi), dlg, nullptr, nullptr, nullptr);
    ctx.list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
        ScaleForDpi(14, dpi), ScaleForDpi(38, dpi), w - ScaleForDpi(28, dpi), ScaleForDpi(250, dpi), dlg, (HMENU)200, nullptr, nullptr);
    for (size_t i = 0; i < variants.size(); ++i) {
        std::wstring line = VariantLabel(variants[i], (int)i);
        SendMessageW(ctx.list, LB_ADDSTRING, 0, (LPARAM)line.c_str());
    }
    HWND okBtn = CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        w - ScaleForDpi(182, dpi), ScaleForDpi(302, dpi), ScaleForDpi(76, dpi), ScaleForDpi(30, dpi), dlg, (HMENU)IDOK, nullptr, nullptr);
    HWND cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        w - ScaleForDpi(96, dpi), ScaleForDpi(302, dpi), ScaleForDpi(76, dpi), ScaleForDpi(30, dpi), dlg, (HMENU)IDCANCEL, nullptr, nullptr);
    for (HWND c : { lab, ctx.list, okBtn, cancelBtn }) if (font) SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(ctx.list);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (!ctx.ok || ctx.sel < 0 || ctx.sel >= (int)variants.size()) return -1;
    return ctx.sel;
}

















