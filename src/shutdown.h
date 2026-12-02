#pragma once
#include "common.h"

// 完成后关机：全部任务完成后弹出倒计时窗口，显示“N 秒后关机，按终止以取消”。
// 真实模式通过 InitiateSystemShutdownExW 带超时请求关机，终止时调用 AbortSystemShutdownW。
// dry-run 模式只走倒计时和日志，不调用任何系统关机 API，用于模拟验证。
class ShutdownGate {
public:
    static ShutdownGate& Inst();
    void Init(HWND parent, HINSTANCE inst, HFONT font);
    void SetDryRun(bool v) { dryRun_ = v; }
    bool DryRun() const { return dryRun_; }
    void SetDefaultSeconds(int s) { defaultSeconds_ = s > 0 ? s : 60; }
    int DefaultSeconds() const { return defaultSeconds_; }
    bool Arm(int seconds = 0);
    void Cancel(const std::wstring& reason);
    bool Armed() const { return hwnd_ != nullptr; }
    bool Fired() const { return fired_; }
    int Remaining() const { return remaining_; }
    HWND Hwnd() const { return hwnd_; }
    std::wstring LastResult() const { return lastResult_; }

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    void Tick();
    void RequestShutdown();
    void UpdateText();
    void CloseWindow();

    HWND parent_ = nullptr;
    HINSTANCE inst_ = nullptr;
    HFONT font_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND hText_ = nullptr;
    int remaining_ = 0;
    int defaultSeconds_ = 60;
    bool dryRun_ = false;
    bool fired_ = false;
    bool requested_ = false;
    std::wstring lastResult_;
};

bool EnableShutdownPrivilege(std::wstring& err);
