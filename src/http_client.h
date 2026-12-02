#pragma once
#include "common.h"

struct HttpResult {
    int status = 0;
    std::string body;
    std::wstring finalUrl;
    int64_t contentLength = -1;
};
using ProgressFn = std::function<bool(int64_t received, int64_t total)>;

void SetHttpProxy(const std::wstring& proxy);
std::wstring GetHttpProxy();
void SetHttpTimeoutMs(int ms);
bool HttpGet(const std::wstring& url, const std::vector<std::wstring>& headers, HttpResult& out, std::wstring& err, size_t maxBody = 8 * 1024 * 1024, ProgressFn progress = nullptr);
bool HttpDownload(const std::wstring& url, const std::wstring& path, const std::vector<std::wstring>& headers, int64_t rangeStart, int64_t rangeEnd, ProgressFn progress, std::wstring& err, int* statusOut = nullptr);
bool HttpPostForm(const std::wstring& url, const std::string& form, HttpResult& out, std::wstring& err);
bool HttpPostJson(const std::wstring& url, const std::string& json, HttpResult& out, std::wstring& err);
