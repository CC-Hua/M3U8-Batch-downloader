#include "common.h"
#include "shutdown.h"

#ifndef SHTDN_REASON_MAJOR_OTHER
#define SHTDN_REASON_MAJOR_OTHER 0x00000000
#endif
#ifndef SHTDN_REASON_MINOR_OTHER
#define SHTDN_REASON_MINOR_OTHER 0x00000000
#endif
#ifndef SHTDN_REASON_FLAG_PLANNED
#define SHTDN_REASON_FLAG_PLANNED 0x80000000
#endif

typedef BOOL(WINAPI* InitiateShutdownExFn)(LPWSTR, LPWSTR, DWORD, BOOL, BOOL, DWORD);
typedef BOOL(WINAPI* AbortShutdownFn)(LPWSTR);

bool EnableShutdownPrivilege(std::wstring& err) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        err = L"打开进程令牌失败，错误码 " + std::to_wstring(GetLastError());
        return false;
    }
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &luid)) {
        err = L"查询关机特权失败，错误码 " + std::to_wstring(GetLastError());
        CloseHandle(token);
        return false;
    }
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    SetLastError(ERROR_SUCCESS);
    BOOL ok = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    DWORD ec = GetLastError();
    CloseHandle(token);
    if (!ok || ec == ERROR_NOT_ALL_ASSIGNED) {
        err = L"当前账户没有关机特权，错误码 " + std::to_wstring(ec);
        return false;
    }
    return true;
}

static const wchar_t* kShutdownClass = L"M3U8ShutdownCountdown";
static const wchar_t* kShutdownMessage = L"M3U8批量下载器：全部任务已完成，系统即将关机。";
static const int kShutdownTimerId = 0x5D01;
static const int kShutdownBtnId = 0x5D02;

ShutdownGate& ShutdownGate::Inst() {
    static ShutdownGate gate;
    return gate;
}

void ShutdownGate::Init(HWND parent, HINSTANCE inst, HFONT font) {
    parent_ = parent;
    inst_ = inst;
    font_ = font;
}

void ShutdownGate::UpdateText() {
    if (!hText_) return;
    std::wstring text;
    if (remaining_ > 0) {
        text = std::to_wstring(remaining_) + L" 秒后关机，按终止以取消";
    } else if (!lastResult_.empty()) {
        text = lastResult_;
    }
    SetWindowTextW(hText_, text.c_str());
}

void ShutdownGate::CloseWindow() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kShutdownTimerId);
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    hText_ = nullptr;
}

bool ShutdownGate::Arm(int seconds) {
    if (seconds <= 0) seconds = defaultSeconds_;
    if (seconds <= 0) seconds = 60;
    if (hwnd_) {
        remaining_ = seconds;
        UpdateText();
        return true;
    }
    if (!parent_ || !inst_) return false;

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &ShutdownGate::Proc;
        wc.hInstance = inst_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = kShutdownClass;
        wc.hIcon = (HICON)LoadImageW(inst_, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        registered = true;
    }

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT rc{ 0, 0, 400, 132 };
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    RECT owner{};
    if (parent_) GetWindowRect(parent_, &owner);
    if (owner.right <= owner.left) { owner.left = 0; owner.top = 0; owner.right = 1280; owner.bottom = 720; }
    int x = owner.left + ((owner.right - owner.left) - w) / 2;
    int y = owner.top + ((owner.bottom - owner.top) - h) / 2;

    remaining_ = seconds;
    fired_ = false;
    requested_ = false;
    lastResult_.clear();

    hwnd_ = CreateWindowExW(exStyle, kShutdownClass, L"完成后关机", style,
        x, y, w, h, parent_, nullptr, inst_, this);
    if (!hwnd_) return false;

    hText_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE,
        12, 14, 376, 32, hwnd_, nullptr, inst_, nullptr);
    if (font_) SendMessageW(hText_, WM_SETFONT, (WPARAM)font_, TRUE);

    HWND btn = CreateWindowExW(0, L"BUTTON", L"终止", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        156, 60, 88, 30, hwnd_, (HMENU)(INT_PTR)kShutdownBtnId, inst_, nullptr);
    if (font_) SendMessageW(btn, WM_SETFONT, (WPARAM)font_, TRUE);

    UpdateText();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, kShutdownTimerId, 1000, nullptr);

    Logger::Inst().Line(L"完成后关机：已进入 " + std::to_wstring(remaining_) + L" 秒倒计时" + (dryRun_ ? L"（模拟模式）" : L""));
    if (!dryRun_) RequestShutdown();
    return true;
}

void ShutdownGate::RequestShutdown() {
    std::wstring err;
    if (!EnableShutdownPrivilege(err)) {
        lastResult_ = L"关机请求失败：" + err;
        Logger::Inst().Error(lastResult_);
        UpdateText();
        return;
    }
    HMODULE adv = LoadLibraryW(L"advapi32.dll");
    InitiateShutdownExFn fn = adv ? (InitiateShutdownExFn)GetProcAddress(adv, "InitiateSystemShutdownExW") : nullptr;
    if (!fn) {
        lastResult_ = L"关机请求失败：系统不支持 InitiateSystemShutdownExW";
        Logger::Inst().Error(lastResult_);
        UpdateText();
        if (adv) FreeLibrary(adv);
        return;
    }
    DWORD reason = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
    BOOL ok = fn(nullptr, const_cast<LPWSTR>(kShutdownMessage), (DWORD)remaining_, FALSE, FALSE, reason);
    DWORD ec = GetLastError();
    FreeLibrary(adv);
    if (!ok) {
        lastResult_ = L"关机请求失败，错误码 " + std::to_wstring(ec);
        Logger::Inst().Error(lastResult_);
        UpdateText();
        return;
    }
    requested_ = true;
    std::wstring line = L"已向系统提交关机请求，超时 " + std::to_wstring(remaining_) + L" 秒";
    Logger::Inst().Line(line);
}

void ShutdownGate::Tick() {
    if (remaining_ > 0) {
        remaining_--;
        if (remaining_ > 0 && remaining_ <= 5) {
            Logger::Inst().Line(L"完成后关机：剩余 " + std::to_wstring(remaining_) + L" 秒");
        }
        UpdateText();
    }
    if (remaining_ <= 0) {
        KillTimer(hwnd_, kShutdownTimerId);
        if (dryRun_) {
            fired_ = true;
            lastResult_ = L"模拟关机：倒计时结束，dry-run 未调用系统关机";
            Logger::Inst().Line(lastResult_);
            UpdateText();
            SetTimer(hwnd_, kShutdownTimerId + 1, 1200, nullptr);
        } else if (requested_) {
            fired_ = true;
            lastResult_ = L"倒计时结束，系统正在关机";
            UpdateText();
        } else {
            fired_ = true;
            lastResult_ = L"倒计时结束，但关机请求未成功，系统不会关机";
            Logger::Inst().Error(lastResult_);
            UpdateText();
        }
    }
}

void ShutdownGate::Cancel(const std::wstring& reason) {
    if (!hwnd_ && !requested_) return;
    std::wstring text = reason.empty() ? L"用户终止关机" : reason;
    if (!dryRun_) {
        HMODULE adv = LoadLibraryW(L"advapi32.dll");
        AbortShutdownFn abortFn = adv ? (AbortShutdownFn)GetProcAddress(adv, "AbortSystemShutdownW") : nullptr;
        if (abortFn) abortFn(nullptr);
        if (adv) FreeLibrary(adv);
    }
    Logger::Inst().Line(L"完成后关机已终止：" + text);
    requested_ = false;
    remaining_ = 0;
    CloseWindow();
}

LRESULT CALLBACK ShutdownGate::Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    ShutdownGate* self = (ShutdownGate*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        self = (ShutdownGate*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        return DefWindowProcW(h, msg, wp, lp);
    }
    switch (msg) {
    case WM_TIMER:
        if (!self) break;
        if (wp == (WPARAM)kShutdownTimerId) self->Tick();
        else if (wp == (WPARAM)(kShutdownTimerId + 1)) {
            KillTimer(h, kShutdownTimerId + 1);
            self->CloseWindow();
            return 0;
        }
        return 0;
    case WM_COMMAND:
        if (self && LOWORD(wp) == kShutdownBtnId) {
            self->Cancel(L"用户点击终止按钮");
            return 0;
        }
        break;
    case WM_CLOSE:
        if (self) self->Cancel(L"用户关闭倒计时窗口");
        return 0;
    case WM_DESTROY:
        if (self) {
            if (self->hwnd_ == h) { self->hwnd_ = nullptr; self->hText_ = nullptr; }
        }
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)(HBRUSH)(COLOR_BTNFACE + 1);
    }
    return DefWindowProcW(h, msg, wp, lp);
}
