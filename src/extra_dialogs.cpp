#include "extra_dialogs.h"

#define IDB_SPONSOR 101

// ---------------- 代理设置 ----------------

static const wchar_t* kProxyClass = L"M3U8RewriteProxyDialog";
static const int kProxyEdit = 100;
static const int kProxyClear = 110;
static const int kProxyIE = 120;
static const int kProxySave = IDOK;

struct ProxyCtx {
    bool done = false;
    bool ok = false;
    std::wstring value;
    HWND edit = nullptr;
};

static HFONT MakeDialogFont(int pointSize, UINT dpi) {
    return CreateDpiFont(pointSize, dpi);
}

static std::wstring QueryIEProxy() {
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG cfg{};
    if (!WinHttpGetIEProxyConfigForCurrentUser(&cfg)) return L"";
    std::wstring raw = cfg.lpszProxy ? cfg.lpszProxy : L"";
    if (cfg.lpszProxy) GlobalFree(cfg.lpszProxy);
    if (cfg.lpszProxyBypass) GlobalFree(cfg.lpszProxyBypass);
    if (cfg.lpszAutoConfigUrl) GlobalFree(cfg.lpszAutoConfigUrl);
    if (raw.empty()) return L"";

    std::wstring lower = ToLowerW(raw);
    size_t p = lower.find(L"http=");
    if (p != std::wstring::npos) {
        raw = raw.substr(p + 5);
        size_t semi = raw.find(L';');
        if (semi != std::wstring::npos) raw = raw.substr(0, semi);
    } else {
        size_t semi = raw.find(L';');
        if (semi != std::wstring::npos) raw = raw.substr(0, semi);
    }
    raw = TrimW(raw);
    if (!raw.empty() && raw.find(L"://") == std::wstring::npos) raw = L"http://" + raw;
    return raw;
}

static LRESULT CALLBACK ProxyDlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    ProxyCtx* ctx = (ProxyCtx*)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(dlg, msg, wp, lp);
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDCANCEL) {
            if (ctx) ctx->done = true;
            DestroyWindow(dlg);
            return 0;
        }
        if (id == kProxySave) {
            if (ctx) {
                HWND edit = ctx->edit ? ctx->edit : GetDlgItem(dlg, kProxyEdit);
                ctx->value = GetWindowTextStr(edit);
                ctx->ok = true;
                ctx->done = true;
            }
            DestroyWindow(dlg);
            return 0;
        }
        if (id == kProxyClear) {
            HWND edit = (ctx && ctx->edit) ? ctx->edit : GetDlgItem(dlg, kProxyEdit);
            SetWindowTextW(edit, L"");
            SetFocus(edit);
            return 0;
        }
        if (id == kProxyIE) {
            std::wstring p = QueryIEProxy();
            HWND edit = (ctx && ctx->edit) ? ctx->edit : GetDlgItem(dlg, kProxyEdit);
            SetWindowTextW(edit, p.c_str());
            SendMessageW(edit, EM_SETSEL, (WPARAM)p.size(), (LPARAM)p.size());
            SetFocus(edit);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (ctx) ctx->done = true;
        DestroyWindow(dlg);
        return 0;
    }
    return DefWindowProcW(dlg, msg, wp, lp);
}

bool ShowProxySettingsDialog(HWND parent, HINSTANCE inst, HFONT font, std::wstring& value) {
    (void)font;
    ProxyCtx ctx;
    ctx.value = value;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ProxyDlgProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kProxyClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME;
    UINT dpi = GetLayoutDpiForWindowCompat(parent);
    auto S = [&](int v) { return ScaleForDpi(v, dpi); };
    RECT rc{ 0, 0, S(380), S(120) };
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    int x = 0, y = 0;
    if (parent) {
        RECT pr{};
        GetWindowRect(parent, &pr);
        x = pr.left + ((pr.right - pr.left) - w) / 2;
        y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    } else {
        x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
        y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    }

    HWND dlg = CreateWindowExW(exStyle, kProxyClass, L"代理设置", style,
        x, y, w, h, parent, nullptr, inst, &ctx);
    if (!dlg) return false;

    HFONT f = MakeDialogFont(9, dpi);
    auto fontFor = [&](HWND c) {
        if (c) {
            SendMessageW(c, WM_SETFONT, (WPARAM)(f ? f : (HFONT)GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        }
    };

    HWND label = CreateWindowExW(0, L"STATIC", L"IP：", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        S(8), S(24), S(40), S(32), dlg, nullptr, inst, nullptr);
    HWND edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        S(56), S(24), S(304), S(32), dlg, (HMENU)(INT_PTR)kProxyEdit, inst, nullptr);
    HWND clear = CreateWindowExW(0, L"BUTTON", L"清空", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        S(5), S(83), S(80), S(32), dlg, (HMENU)(INT_PTR)kProxyClear, inst, nullptr);
    HWND ie = CreateWindowExW(0, L"BUTTON", L"获取IE代理", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        S(84), S(83), S(80), S(32), dlg, (HMENU)(INT_PTR)kProxyIE, inst, nullptr);
    HWND save = CreateWindowExW(0, L"BUTTON", L"保存", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        S(288), S(83), S(80), S(32), dlg, (HMENU)(INT_PTR)kProxySave, inst, nullptr);
    for (HWND c : { label, edit, clear, ie, save }) fontFor(c);
    ctx.edit = edit;
    SetWindowTextW(edit, ctx.value.c_str());
    SendMessageW(edit, EM_SETSEL, 0, -1);
    EnableWindow(parent, FALSE);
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
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    if (f) DeleteObject(f);
    if (ctx.ok) value = ctx.value;
    return ctx.ok;
}

// ---------------- 感谢支持 ----------------

static const wchar_t* kSponsorClass = L"M3U8RewriteSponsorDialog";

struct SponsorCtx {
    bool done = false;
    HBITMAP bmp = nullptr;
    HINSTANCE inst = nullptr;
};

static LRESULT CALLBACK SponsorDlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    SponsorCtx* ctx = (SponsorCtx*)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(dlg, msg, wp, lp);
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(dlg, &ps);
        RECT rc{};
        GetClientRect(dlg, &rc);
        HBRUSH white = (HBRUSH)GetStockObject(WHITE_BRUSH);
        FillRect(dc, &rc, white);
        if (ctx && ctx->bmp) {
            HDC mem = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(mem, ctx->bmp);
            BITMAP bm{};
            GetObjectW(ctx->bmp, sizeof(bm), &bm);
            if (bm.bmWidth > 0 && bm.bmHeight > 0) {
                SetStretchBltMode(dc, HALFTONE);
                StretchBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
            }
            SelectObject(mem, old);
            DeleteDC(mem);
        }
        EndPaint(dlg, &ps);
        return 0;
    }
    case WM_CLOSE:
        if (ctx) ctx->done = true;
        DestroyWindow(dlg);
        return 0;
    case WM_DESTROY:
        if (ctx && ctx->bmp) {
            DeleteObject(ctx->bmp);
            ctx->bmp = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(dlg, msg, wp, lp);
}

void ShowSponsorDialog(HWND parent, HINSTANCE inst, HFONT font) {
    (void)font;
    SponsorCtx ctx;
    ctx.inst = inst;
    ctx.bmp = (HBITMAP)LoadImageW(inst, MAKEINTRESOURCEW(IDB_SPONSOR), IMAGE_BITMAP, 0, 0, LR_DEFAULTCOLOR);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SponsorDlgProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = kSponsorClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (ctx.bmp) DeleteObject(ctx.bmp);
        return;
    }

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME;
    UINT dpi = GetLayoutDpiForWindowCompat(parent);
    RECT rc{ 0, 0, ScaleForDpi(488, dpi), ScaleForDpi(283, dpi) };
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    int x = 0, y = 0;
    if (parent) {
        RECT pr{};
        GetWindowRect(parent, &pr);
        x = pr.left + ((pr.right - pr.left) - w) / 2;
        y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    } else {
        x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
        y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    }

    HWND dlg = CreateWindowExW(exStyle, kSponsorClass, L"感谢支持", style,
        x, y, w, h, parent, nullptr, inst, &ctx);
    if (!dlg) {
        if (ctx.bmp) DeleteObject(ctx.bmp);
        return;
    }
    HICON icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTCOLOR);
    if (icon) {
        SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon);
    }

    EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);

    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
}

// ---------------- 填入协议头 ----------------

static const wchar_t* kHeaderStoreName = L"协议头预设.txt";
static const wchar_t* kHeaderClass = L"M3U8RewriteHeadersDialog";
static const int kHeaderEdit = 100;
static const int kHeaderKeep = 120;
static const int kHeaderCombo = 130;
static const int kHeaderOk = 110;

static std::wstring HeaderStorePath() {
    return JoinPath(GetExeDir(), kHeaderStoreName);
}

void LoadHeaderSettings(std::wstring& value, bool& keepContent, std::vector<HeaderPreset>& presets) {
    value.clear();
    keepContent = false;
    presets.clear();
    std::string raw = ReadFileTextUtf8(HeaderStorePath());
    if (raw.empty()) return;
    for (const std::wstring& rawLine : SplitW(Utf8ToWide(raw), L'\n')) {
        std::wstring line = TrimW(rawLine);
        if (line.empty()) continue;
        if (line.rfind(L"keep=", 0) == 0) {
            keepContent = line.substr(5) == L"1";
        } else if (line.rfind(L"content=", 0) == 0) {
            value = Utf8ToWide(Base64Decode(WideToUtf8(line.substr(8))));
        } else if (line.rfind(L"preset=", 0) == 0) {
            std::wstring body = line.substr(7);
            size_t bar = body.find(L'|');
            if (bar == std::wstring::npos) continue;
            HeaderPreset p;
            p.name = Utf8ToWide(Base64Decode(WideToUtf8(body.substr(0, bar))));
            p.value = Utf8ToWide(Base64Decode(WideToUtf8(body.substr(bar + 1))));
            if (!p.name.empty()) presets.push_back(p);
        }
    }
}

void SaveHeaderSettings(const std::wstring& value, bool keepContent, const std::vector<HeaderPreset>& presets) {
    std::string text = "keep=";
    text += keepContent ? "1\n" : "0\n";
    text += "content=" + Base64Encode(WideToUtf8(value)) + "\n";
    for (const auto& p : presets) {
        text += "preset=" + Base64Encode(WideToUtf8(p.name)) + "|" +
            Base64Encode(WideToUtf8(p.value)) + "\n";
    }
    WriteFileTextUtf8(HeaderStorePath(), text);
}

static const wchar_t* kHeaderPromptClass = L"M3U8RewriteHeaderPrompt";

struct HeaderPromptCtx {
    bool done = false;
    bool ok = false;
    std::wstring title;
    std::wstring label;
    std::wstring value;
    HWND edit = nullptr;
};

static LRESULT CALLBACK HeaderPromptProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    HeaderPromptCtx* ctx = (HeaderPromptCtx*)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(dlg, msg, wp, lp);
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDOK) {
            if (ctx) {
                ctx->value = GetWindowTextStr(ctx->edit);
                ctx->ok = true;
                ctx->done = true;
            }
            DestroyWindow(dlg);
            return 0;
        }
        if (id == IDCANCEL) {
            if (ctx) ctx->done = true;
            DestroyWindow(dlg);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (ctx) ctx->done = true;
        DestroyWindow(dlg);
        return 0;
    }
    return DefWindowProcW(dlg, msg, wp, lp);
}

static std::wstring PromptHeaderText(HWND parent, HINSTANCE inst, const std::wstring& title,
                                     const std::wstring& label, const std::wstring& initial) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HeaderPromptProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = kHeaderPromptClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    UINT dpi = GetLayoutDpiForWindowCompat(parent);
    auto S = [&](int v) { return ScaleForDpi(v, dpi); };
    HFONT f = MakeDialogFont(9, dpi);
    int clientW = S(330), clientH = S(112);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT wr{ 0, 0, clientW, clientH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    int wndW = wr.right - wr.left, wndH = wr.bottom - wr.top;
    RECT pr{}; GetWindowRect(parent, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;
    HeaderPromptCtx ctx;
    ctx.title = title;
    ctx.label = label;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kHeaderPromptClass, title.c_str(),
        style, x, y, wndW, wndH, parent, nullptr, inst, &ctx);
    if (!dlg) { if (f) DeleteObject(f); return L""; }
    HWND lab = CreateWindowExW(0, L"STATIC", label.c_str(), WS_CHILD | WS_VISIBLE,
        S(12), S(14), clientW - S(24), S(20), dlg, nullptr, nullptr, nullptr);
    ctx.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initial.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        S(12), S(40), clientW - S(24), S(26), dlg, (HMENU)100, nullptr, nullptr);
    HWND ok = CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        clientW - S(164), S(76), S(72), S(28), dlg, (HMENU)IDOK, nullptr, nullptr);
    HWND cancel = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        clientW - S(84), S(76), S(72), S(28), dlg, (HMENU)IDCANCEL, nullptr, nullptr);
    for (HWND c : { lab, ctx.edit, ok, cancel }) SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(ctx.edit);
    SendMessageW(ctx.edit, EM_SETSEL, 0, -1);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    std::wstring result = ctx.value;
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (f) DeleteObject(f);
    return result;
}

struct HeaderCtx {
    bool done = false;
    bool ok = false;
    bool keepContent = false;
    std::wstring value;
    std::vector<HeaderPreset> presets;
    HWND edit = nullptr;
    HWND keep = nullptr;
    HWND combo = nullptr;
    HFONT font = nullptr;
    UINT dpi = 96;
};

static void RefreshHeaderCombo(HeaderCtx& ctx) {
    SendMessageW(ctx.combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(ctx.combo, CB_ADDSTRING, 0, (LPARAM)L"保存预设");
    SendMessageW(ctx.combo, CB_ADDSTRING, 0, (LPARAM)L"删除预设");
    SendMessageW(ctx.combo, CB_ADDSTRING, 0, (LPARAM)L"────────");
    for (const auto& p : ctx.presets) {
        SendMessageW(ctx.combo, CB_ADDSTRING, 0, (LPARAM)p.name.c_str());
    }
    SendMessageW(ctx.combo, CB_SETCURSEL, (WPARAM)-1, 0);
}

static void SaveHeaderDialogState(HeaderCtx& ctx) {
    ctx.value = GetWindowTextStr(ctx.edit);
    ctx.keepContent = SendMessageW(ctx.keep, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void SaveHeaderPreset(HWND dlg, HeaderCtx& ctx);
static void DeleteHeaderPreset(HWND dlg, HeaderCtx& ctx);
static void ApplyHeaderPreset(HeaderCtx& ctx, int index);

static LRESULT CALLBACK HeaderDlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    HeaderCtx* ctx = (HeaderCtx*)GetWindowLongPtrW(dlg, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(dlg, msg, wp, lp);
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == kHeaderCombo && code == CBN_SELCHANGE && ctx) {
            int sel = (int)SendMessageW(ctx->combo, CB_GETCURSEL, 0, 0);
            if (sel == 0) SaveHeaderPreset(dlg, *ctx);
            else if (sel == 1) DeleteHeaderPreset(dlg, *ctx);
            else if (sel >= 3) ApplyHeaderPreset(*ctx, sel - 3);
            SendMessageW(ctx->combo, CB_SETCURSEL, (WPARAM)-1, 0);
            return 0;
        }
        if (id == kHeaderOk || id == IDOK) {
            if (ctx) {
                SaveHeaderDialogState(*ctx);
                ctx->ok = true;
                ctx->done = true;
            }
            DestroyWindow(dlg);
            return 0;
        }
        if (id == IDCANCEL) {
            if (ctx) ctx->done = true;
            DestroyWindow(dlg);
            return 0;
        }
        break;
    }
    case WM_MEASUREITEM: {
        auto mis = (MEASUREITEMSTRUCT*)lp;
        if (ctx && mis && mis->CtlID == kHeaderCombo) {
            mis->itemHeight = (UINT)ScaleForDpi(20, ctx->dpi);
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto dis = (DRAWITEMSTRUCT*)lp;
        if (!ctx || !dis || dis->CtlID != kHeaderCombo) break;
        wchar_t text[512] = L"";
        if (dis->itemID != (UINT)-1 && dis->itemID != 2 && ctx->combo) {
            SendMessageW(ctx->combo, CB_GETLBTEXT, dis->itemID, (LPARAM)text);
        }
        bool selected = (dis->itemState & ODS_SELECTED) != 0;
        HBRUSH bg = CreateSolidBrush(GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
        FillRect(dis->hDC, &dis->rcItem, bg);
        DeleteObject(bg);
        if (dis->itemID == 2) {
            int y = (dis->rcItem.top + dis->rcItem.bottom) / 2;
            HPEN pen = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_3DSHADOW));
            HGDIOBJ old = SelectObject(dis->hDC, pen);
            MoveToEx(dis->hDC, dis->rcItem.left + ScaleForDpi(6, ctx->dpi), y, nullptr);
            LineTo(dis->hDC, dis->rcItem.right - ScaleForDpi(6, ctx->dpi), y);
            SelectObject(dis->hDC, old);
            DeleteObject(pen);
        } else {
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
            RECT r = dis->rcItem;
            r.left += ScaleForDpi(4, ctx->dpi);
            DrawTextW(dis->hDC, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        }
        return TRUE;
    }
    case WM_CLOSE:
        if (ctx) ctx->done = true;
        DestroyWindow(dlg);
        return 0;
    }
    return DefWindowProcW(dlg, msg, wp, lp);
}

static void SaveHeaderPreset(HWND dlg, HeaderCtx& ctx) {
    std::wstring name = PromptHeaderText(dlg, GetModuleHandleW(nullptr),
        L"请输入预设名称", L"预设名称：", L"");
    if (name.empty()) return;
    std::wstring value = GetWindowTextStr(ctx.edit);
    bool found = false;
    for (auto& p : ctx.presets) {
        if (p.name == name) { p.value = value; found = true; break; }
    }
    if (!found) ctx.presets.push_back({ name, value });
    RefreshHeaderCombo(ctx);
}

static void DeleteHeaderPreset(HWND dlg, HeaderCtx& ctx) {
    std::wstring name = PromptHeaderText(dlg, GetModuleHandleW(nullptr),
        L"请输入预设名称", L"预设名称：", L"");
    if (name.empty()) return;
    auto it = std::find_if(ctx.presets.begin(), ctx.presets.end(),
        [&](const HeaderPreset& p) { return p.name == name; });
    if (it == ctx.presets.end()) {
        MessageBoxW(dlg, L"未找到该预设", L"删除预设", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring ask = L"确认删除预设-" + name + L"？";
    if (MessageBoxW(dlg, ask.c_str(), L"删除预设", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    ctx.presets.erase(it);
    RefreshHeaderCombo(ctx);
}

static void ApplyHeaderPreset(HeaderCtx& ctx, int index) {
    if (index < 0 || index >= (int)ctx.presets.size()) return;
    std::wstring v = ctx.presets[index].value;
    if (SendMessageW(ctx.keep, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        std::wstring cur = GetWindowTextStr(ctx.edit);
        if (!cur.empty()) {
            if (cur.size() < 2 || cur.substr(cur.size() - 2) != L"\r\n") cur += L"\r\n";
            cur += v;
            v = cur;
        }
    }
    SetWindowTextW(ctx.edit, v.c_str());
    SetFocus(ctx.edit);
    SendMessageW(ctx.edit, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
}

bool ShowHeadersEditorDialog(HWND parent, HINSTANCE inst, HFONT font,
                             std::wstring& value, bool& keepContent,
                             std::vector<HeaderPreset>& presets) {
    (void)font;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HeaderDlgProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = kHeaderClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    UINT dpi = GetLayoutDpiForWindowCompat(parent);
    auto S = [&](int v) { return ScaleForDpi(v, dpi); };
    HFONT f = MakeDialogFont(9, dpi);
    int clientW = S(374), clientH = S(225);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX |
        WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    RECT wr{ 0, 0, clientW, clientH };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_WINDOWEDGE);
    int wndW = wr.right - wr.left, wndH = wr.bottom - wr.top;
    RECT pr{}; GetWindowRect(parent, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;

    HeaderCtx ctx;
    ctx.value = value;
    ctx.keepContent = keepContent;
    ctx.presets = presets;
    ctx.font = f;
    ctx.dpi = dpi;
    HWND dlg = CreateWindowExW(WS_EX_WINDOWEDGE, kHeaderClass, L"填入协议头",
        style, x, y, wndW, wndH, parent, nullptr, inst, &ctx);
    if (!dlg) { if (f) DeleteObject(f); return false; }

    ctx.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL,
        S(2), S(3), S(368), S(184), dlg, (HMENU)kHeaderEdit, nullptr, nullptr);
    ctx.keep = CreateWindowExW(0, L"BUTTON", L"保留内容？",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        S(16), S(202), S(104), S(16), dlg, (HMENU)kHeaderKeep, nullptr, nullptr);
    HWND label = CreateWindowExW(0, L"STATIC", L"预设：", WS_CHILD | WS_VISIBLE | SS_LEFT,
        S(136), S(202), S(48), S(16), dlg, (HMENU)140, nullptr, nullptr);
    ctx.combo = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST |
        CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
        S(184), S(200), S(96), S(220), dlg, (HMENU)kHeaderCombo, nullptr, nullptr);
    HWND ok = CreateWindowExW(0, L"BUTTON", L"确定",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        S(288), S(194), S(72), S(32), dlg, (HMENU)kHeaderOk, nullptr, nullptr);
    for (HWND c : { ctx.edit, ctx.keep, label, ctx.combo, ok }) SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    SendMessageW(ctx.combo, CB_SETITEMHEIGHT, (WPARAM)-1, S(17));
    SendMessageW(ctx.combo, CB_SETITEMHEIGHT, 0, S(17));
    SetWindowTextW(ctx.edit, ctx.value.c_str());
    SendMessageW(ctx.keep, BM_SETCHECK, ctx.keepContent ? BST_CHECKED : BST_UNCHECKED, 0);
    RefreshHeaderCombo(ctx);

    HICON icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTCOLOR);
    if (icon) {
        SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon);
    }
    EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(ctx.edit);
    SendMessageW(ctx.edit, EM_SETSEL, 0, 0);

    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (ctx.ok) {
        value = ctx.value;
        keepContent = ctx.keepContent;
        presets = ctx.presets;
        SaveHeaderSettings(value, keepContent, presets);
    }
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (f) DeleteObject(f);
    return ctx.ok;
}




