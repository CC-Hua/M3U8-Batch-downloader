#pragma once
#include "common.h"

struct HeaderPreset {
    std::wstring name;
    std::wstring value;
};

// 协议头配置（exe 目录 协议头预设.txt）：内容、保留勾选、预设列表。
void LoadHeaderSettings(std::wstring& value, bool& keepContent, std::vector<HeaderPreset>& presets);
void SaveHeaderSettings(const std::wstring& value, bool keepContent, const std::vector<HeaderPreset>& presets);

// 代理设置窗口：IP 输入 + 清空 / 获取IE代理 / 保存，与原版 380x152 布局一致。
// 返回 true 表示用户点了“保存”，value 为输入框内容（未 Trim，由调用方处理）。
bool ShowProxySettingsDialog(HWND parent, HINSTANCE inst, HFONT font, std::wstring& value);

// “感谢支持”窗口：488x288 客户区，位图资源 101 内含支付宝/微信二维码。
void ShowSponsorDialog(HWND parent, HINSTANCE inst, HFONT font);

// “填入协议头”窗口：原版 380x259，多行编辑 + 保留内容？ + 预设 + 确定。
// 返回 true 表示用户点了“确定”；value/keepContent 为最新值，预设文件随窗口保存。
bool ShowHeadersEditorDialog(HWND parent, HINSTANCE inst, HFONT font,
                             std::wstring& value, bool& keepContent,
                             std::vector<HeaderPreset>& presets);
