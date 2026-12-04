#include "merge_dialog.h"
#include "aes.h"
#include "task.h"
#include <ctime>
#include <cctype>
#include <cwctype>
#include <cstdio>

static const wchar_t* kMergeClass = L"M3U8RewriteMergeDialog";

// 与原版一致的菜单命令 ID
enum {
    IDM_MERGE_CLEAR_ON_DROP = 20001,
    IDM_MERGE_TIMESTAMP_NAME = 20002,
    IDM_MERGE_CLEAR_TEMP = 20003,
    IDM_MERGE_NAME_TIME = 20005,
    IDM_MERGE_NAME_FOLDER = 20006,
    IDM_MERGE_FORCE_CONCAT = 20007,
    IDM_MERGE_RESORT = 20008,
    IDC_MERGE_LIST = 100,
    IDC_MERGE_KEY = 120,
    IDC_MERGE_IV = 130,
    IDC_MERGE_GROUP = 110,
    IDC_MERGE_KEY_LABEL = 140,
    IDC_MERGE_IV_LABEL = 150,
    IDC_MERGE_CLEAR = 160,
    IDC_MERGE_OK = 170,
    IDC_MERGE_FONT_MINUS = 180,
    IDC_MERGE_FONT_PLUS = 190
};

struct MergeSettings {
    bool clearOnDrop = true;
    bool timestampName = true;
    bool folderStrategy = false;
    bool forceConcat = false;
    bool resort = false;
    int fontHeight = -16;
    std::wstring key;
    std::wstring iv;
};
static MergeSettings g_merge;

struct MergeDlgCtx {
    HWND dlg = nullptr;
    HWND list = nullptr;
    HWND keyEdit = nullptr;
    HWND ivEdit = nullptr;
    HFONT uiFont = nullptr;
    HFONT listFont = nullptr;
    bool ownUiFont = false;
    bool done = false;
    bool running = false;
    UINT dpi = 96;
};

static std::wstring ExeMergeDir() { return JoinPath(GetExeDir(), L"merge"); }
static std::wstring ExeOutputDir() { return JoinPath(GetExeDir(), L"output"); }

static bool IsHexW(const std::wstring& s) {
    if (s.empty()) return false;
    for (wchar_t c : s) if (!iswxdigit(c)) return false;
    return true;
}

static bool ParseKeyMaterial(const std::wstring& raw, size_t wantBytes, std::vector<uint8_t>& out) {
    out.clear();
    std::wstring s = TrimW(raw);
    if (s.empty()) return false;
    if (s.size() >= 2 && s[0] == L'0' && (s[1] == L'x' || s[1] == L'X')) s = s.substr(2);
    if (s.size() == wantBytes * 2 && IsHexW(s)) {
        out.resize(wantBytes);
        for (size_t i = 0; i < wantBytes; ++i) {
            auto hex = [](wchar_t c) -> int {
                if (c >= L'0' && c <= L'9') return c - L'0';
                if (c >= L'a' && c <= L'f') return c - L'a' + 10;
                if (c >= L'A' && c <= L'F') return c - L'A' + 10;
                return 0;
            };
            out[i] = (uint8_t)((hex(s[i * 2]) << 4) | hex(s[i * 2 + 1]));
        }
        return true;
    }
    // 兼容直接粘贴 base64 的 key/iv
    std::string decoded = Base64Decode(WideToUtf8(s));
    if (decoded.size() == wantBytes) {
        out.assign(decoded.begin(), decoded.end());
        return true;
    }
    return false;
}

static std::wstring HexLowerW(const std::vector<uint8_t>& data) {
    static const wchar_t* kHex = L"0123456789abcdef";
    std::wstring s;
    s.reserve(data.size() * 2);
    for (uint8_t b : data) {
        s.push_back(kHex[b >> 4]);
        s.push_back(kHex[b & 0x0F]);
    }
    return s;
}

static std::wstring ParentFolderName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos || slash == 0) return L"";
    std::wstring parent = path.substr(0, slash);
    size_t slash2 = parent.find_last_of(L"\\/");
    if (slash2 == std::wstring::npos) return parent;
    return parent.substr(slash2 + 1);
}

static std::wstring LowerExt(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return L"";
    return ToLowerW(path.substr(dot));
}

static void AppendLine(std::string& s, const std::string& line) {
    s += line;
    s += "\r\n";
}

static std::string BuildPlaylist(const std::vector<std::wstring>& files,
    const std::vector<uint8_t>& key, const std::vector<uint8_t>& iv, bool withKey) {
    std::string out;
    AppendLine(out, "#EXTM3U");
    if (withKey) {
        AppendLine(out, "#EXT-XYYX-NREPACK");
        std::string keyB64 = Base64Encode(std::string(key.begin(), key.end()));
        std::string line = "#EXT-X-KEY:METHOD=AES-128,URI=\"base64:" + keyB64 + "\",IV=0x" + WideToUtf8(HexLowerW(iv));
        AppendLine(out, line);
    }
    for (size_t i = 0; i < files.size(); ++i) {
        AppendLine(out, "file@" + WideToUtf8(files[i]));
        if (withKey) AppendLine(out, "#EXT-X-DISCONTINUITY");
    }
    return out;
}

static bool ConcatBinary(const std::vector<std::wstring>& files, const std::wstring& outPath, std::wstring& err) {
    HANDLE h = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = L"创建临时合并文件失败"; return false; }
    bool ok = true;
    std::vector<uint8_t> buf;
    for (const auto& f : files) {
        if (!ReadFileBytes(f, buf)) { ok = false; err = L"读取分片失败：" + f; break; }
        size_t done = 0;
        while (done < buf.size()) {
            DWORD wr = 0;
            if (!WriteFile(h, buf.data() + done, (DWORD)(buf.size() - done), &wr, nullptr) || wr == 0) {
                ok = false; err = L"写入临时合并文件失败"; break;
            }
            done += wr;
        }
        if (!ok) break;
    }
    CloseHandle(h);
    if (!ok) DeleteFileW(outPath.c_str());
    return ok;
}

static bool FindFFmpeg(std::wstring& ff) {
    ff = JoinPath(GetExeDir(), L"ffmpeg.exe");
    if (FileExists(ff)) return true;
    wchar_t buf[MAX_PATH] = L"";
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, buf, nullptr) > 0) {
        ff = buf;
        return true;
    }
    return false;
}

static bool MergeWithFFmpeg(const std::vector<std::wstring>& files, const std::wstring& outPath,
    const std::wstring& workDir, bool forceConcat, std::wstring& err) {
    std::wstring ff;
    if (!FindFFmpeg(ff)) { err = L"未找到 ffmpeg.exe"; return false; }
    EnsureDir(workDir);
    EnsureDir(ExeOutputDir());

    bool allTs = true;
    for (const auto& f : files) if (LowerExt(f) != L".ts") { allTs = false; break; }

    std::wstring ffArgs;
    std::wstring prePath;
    if (forceConcat || !allTs) {
        std::wstring listPath = JoinPath(workDir, L"concat_list.txt");
        std::string list;
        for (const auto& f : files) {
            std::wstring p = f;
            std::replace(p.begin(), p.end(), L'\\', L'/');
            std::wstring q;
            for (wchar_t c : p) { if (c == L'\'') q += L"'\\''"; else q.push_back(c); }
            list += "file '" + WideToUtf8(q) + "'\r\n";
        }
        if (!WriteFileTextUtf8(listPath, list)) { err = L"写入 concat 列表失败"; return false; }
        ffArgs = L"-hide_banner -loglevel warning -y -f concat -safe 0 -i \"" + listPath + L"\" -c copy -bsf:a aac_adtstoasc \"" + outPath + L"\"";
    } else {
        // 默认路径：先做 TS 二进制预合并，再一次性转封装，避免 concat 逐文件探测。
        prePath = JoinPath(workDir, L"premerge.ts");
        if (!ConcatBinary(files, prePath, err)) return false;
        ffArgs = L"-hide_banner -loglevel warning -y -i \"" + prePath + L"\" -c copy -bsf:a aac_adtstoasc \"" + outPath + L"\"";
    }

    std::wstring cmd = L"\"" + ff + L"\" " + ffArgs;
    DWORD code = 1;
    bool started = RunProcessHidden(cmd, workDir, code, err);
    if (!prePath.empty()) DeleteFileW(prePath.c_str());
    if (!started) return false;
    if (code != 0) {
        wchar_t msg[96];
        swprintf_s(msg, L"FFmpeg 退出码 %lu", code);
        err = msg;
        return false;
    }
    if (!FileExists(outPath)) { err = L"未生成输出文件"; return false; }
    return true;
}

static bool DecryptSegments(const std::vector<std::wstring>& files, const std::vector<uint8_t>& key,
    const std::vector<uint8_t>& iv, const std::wstring& tempDir, std::vector<std::wstring>& outFiles, std::wstring& err) {
    DeleteDirRecursive(tempDir);
    if (!EnsureDir(tempDir)) { err = L"创建解密临时目录失败"; return false; }
    outFiles.clear();
    for (size_t i = 0; i < files.size(); ++i) {
        std::vector<uint8_t> data;
        if (!ReadFileBytes(files[i], data)) { err = L"读取分片失败：" + files[i]; return false; }
        std::vector<uint8_t> plain;
        if (!AesDecrypt(key, iv, false, data, plain) || plain.empty()) {
            err = L"文件解码失败，请检查key是否正确";
            return false;
        }
        if (LowerExt(files[i]) == L".ts") {
            bool syncOk = plain[0] == 0x47 && (plain.size() < 188 || plain[188] == 0x47);
            if (!syncOk) { err = L"文件解码失败，请检查key是否正确"; return false; }
        }
        wchar_t name[32];
        swprintf_s(name, L"%04u.ts", (unsigned)i);
        std::wstring p = JoinPath(tempDir, name);
        if (!WriteFileBytes(p, plain)) { err = L"写入解密分片失败"; return false; }
        outFiles.push_back(p);
    }
    return true;
}

static std::vector<std::wstring> ReadListFiles(HWND list) {
    std::vector<std::wstring> files;
    int n = (int)SendMessageW(list, LB_GETCOUNT, 0, 0);
    for (int i = 0; i < n; ++i) {
        int len = (int)SendMessageW(list, LB_GETTEXTLEN, i, 0);
        if (len < 0) continue;
        std::wstring s((size_t)len + 1, L'\0');
        SendMessageW(list, LB_GETTEXT, i, (LPARAM)&s[0]);
        s.resize((size_t)len);
        files.push_back(s);
    }
    return files;
}

static void ClearList(HWND list) {
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
}

static void AddFileToList(HWND list, const std::wstring& path) {
    if (path.empty()) return;
    LRESULT idx = SendMessageW(list, LB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)path.c_str());
    if (idx != LB_ERR) return;
    SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)path.c_str());
}

static void AddPathRecursive(HWND list, const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(JoinPath(path, L"*.ts").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                AddFileToList(list, JoinPath(path, fd.cFileName));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        return;
    }
    AddFileToList(list, path);
}

static void SortList(HWND list) {
    auto files = ReadListFiles(list);
    if (files.size() < 2) return;
    std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    ClearList(list);
    for (const auto& f : files) SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)f.c_str());
}

static void RemoveSelected(HWND list) {
    int n = (int)SendMessageW(list, LB_GETCOUNT, 0, 0);
    for (int i = n - 1; i >= 0; --i) {
        if (SendMessageW(list, LB_GETSEL, i, 0) > 0) SendMessageW(list, LB_DELETESTRING, i, 0);
    }
}

static void HandleDrop(MergeDlgCtx* ctx, HDROP drop) {
    if (!ctx || !drop) return;
    if (g_merge.clearOnDrop) ClearList(ctx->list);
    UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(drop, i, nullptr, 0);
        if (len == 0) continue;
        std::wstring path(len + 1, L'\0');
        DragQueryFileW(drop, i, &path[0], len + 1);
        path.resize(len);
        AddPathRecursive(ctx->list, path);
    }
    DragFinish(drop);
    if (g_merge.resort) SortList(ctx->list);
}

static void UpdateMenuChecks(HWND dlg) {
    HMENU menu = GetMenu(dlg);
    if (!menu) return;
    auto set = [&](int id, bool on) {
        CheckMenuItem(menu, id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
    };
    set(IDM_MERGE_CLEAR_ON_DROP, g_merge.clearOnDrop);
    set(IDM_MERGE_TIMESTAMP_NAME, g_merge.timestampName);
    set(IDM_MERGE_FORCE_CONCAT, g_merge.forceConcat);
    set(IDM_MERGE_RESORT, g_merge.resort);
    CheckMenuRadioItem(menu, IDM_MERGE_NAME_TIME, IDM_MERGE_NAME_FOLDER,
        g_merge.folderStrategy ? IDM_MERGE_NAME_FOLDER : IDM_MERGE_NAME_TIME, MF_BYCOMMAND);
}

static void ApplyListFont(MergeDlgCtx* ctx) {
    if (!ctx || !ctx->list) return;
    if (ctx->listFont) { DeleteObject(ctx->listFont); ctx->listFont = nullptr; }
    int fontHeight = g_merge.fontHeight;
    if (fontHeight < 0) fontHeight = -ScaleForDpi(-fontHeight, ctx->dpi);
    else fontHeight = ScaleForDpi(fontHeight, ctx->dpi);
    ctx->listFont = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    SendMessageW(ctx->list, WM_SETFONT, (WPARAM)ctx->listFont, TRUE);
    InvalidateRect(ctx->list, nullptr, TRUE);
}

static void ClearTempFiles(HWND owner) {
    std::wstring dir = ExeMergeDir();
    int removed = 0;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(JoinPath(dir, L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = JoinPath(dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (DeleteDirRecursive(p)) removed++;
            } else {
                std::wstring low = ToLowerW(fd.cFileName);
                if (low.size() >= 5 && low.substr(low.size() - 5) == L".m3u8") {
                    if (DeleteFileW(p.c_str())) removed++;
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::wstring msg = removed > 0 ? L"临时目录已清空（" + std::to_wstring(removed) + L" 项）。" : L"临时目录已经是空的。";
    MessageBoxW(owner, msg.c_str(), L"合并助手", MB_OK | MB_ICONINFORMATION);
}

static void DoMerge(MergeDlgCtx* ctx) {
    if (!ctx || ctx->running) return;
    std::vector<std::wstring> files = ReadListFiles(ctx->list);
    if (files.empty()) {
        MessageBoxW(ctx->dlg, L"请先添加需要合并的分片文件。", L"合并助手", MB_OK | MB_ICONINFORMATION);
        return;
    }

    ctx->running = true;
    EnableWindow(ctx->dlg, FALSE);
    HCURSOR oldCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));

    std::wstring mergeDir = ExeMergeDir();
    std::wstring outputDir = ExeOutputDir();
    EnsureDir(mergeDir);
    EnsureDir(outputDir);

    long long now = (long long)time(nullptr);
    std::wstring stamp = std::to_wstring(now);

    std::vector<uint8_t> key, iv;
    std::wstring keyText = GetWindowTextStr(ctx->keyEdit);
    std::wstring ivText = GetWindowTextStr(ctx->ivEdit);
    bool withKey = !TrimW(keyText).empty();
    if (withKey) {
        if (!ParseKeyMaterial(keyText, 16, key)) {
            MessageBoxW(ctx->dlg, L"KEY 格式不正确，请填写 32 位十六进制或 base64 的 AES-128 密钥。", L"合并助手", MB_OK | MB_ICONWARNING);
            EnableWindow(ctx->dlg, TRUE);
            SetCursor(oldCursor);
            ctx->running = false;
            return;
        }
        if (TrimW(ivText).empty()) {
            iv.assign(16, 0);
        } else if (!ParseKeyMaterial(ivText, 16, iv)) {
            MessageBoxW(ctx->dlg, L"IV 格式不正确，请填写 32 位十六进制或 base64。", L"合并助手", MB_OK | MB_ICONWARNING);
            EnableWindow(ctx->dlg, TRUE);
            SetCursor(oldCursor);
            ctx->running = false;
            return;
        }
    }

    // 原版产物：merge\<Unix秒>.m3u8，逐行 file@绝对路径；带 KEY 时附加 NREPACK/KEY/DISCONTINUITY。
    std::wstring playlistPath = JoinPath(mergeDir, stamp + L".m3u8");
    std::string playlist = BuildPlaylist(files, key, iv, withKey);
    WriteFileTextUtf8(playlistPath, playlist);

    if (!g_merge.timestampName) {
        MessageBoxW(ctx->dlg, L"路径已生成，请填写文件名后手动添加", L"信息：", MB_OK | MB_ICONINFORMATION);
        EnableWindow(ctx->dlg, TRUE);
        SetCursor(oldCursor);
        ctx->running = false;
        return;
    }

    std::wstring base;
    if (g_merge.folderStrategy) base = SanitizeFileName(ParentFolderName(files[0]));
    if (base.empty()) base = stamp;
    std::wstring outPath = JoinPath(outputDir, base + L".mp4");

    std::vector<std::wstring> mergeFiles = files;
    std::wstring tempDir = JoinPath(mergeDir, L".tmp_" + stamp);
    if (withKey) {
        std::wstring err;
        if (!DecryptSegments(files, key, iv, tempDir, mergeFiles, err)) {
            DeleteDirRecursive(tempDir);
            MessageBoxW(ctx->dlg, err.c_str(), L"合并助手", MB_OK | MB_ICONERROR);
            EnableWindow(ctx->dlg, TRUE);
            SetCursor(oldCursor);
            ctx->running = false;
            return;
        }
        tempDir = JoinPath(mergeDir, L".tmp_" + stamp);
    }

    std::wstring err;
    bool ok = MergeWithFFmpeg(mergeFiles, outPath, mergeDir, g_merge.forceConcat, err);
    if (!ok) {
        MessageBoxW(ctx->dlg, (L"合并失败：" + err).c_str(), L"合并助手", MB_OK | MB_ICONERROR);
    } else {
        Logger::Inst().Line(L"合并助手：已生成 " + outPath);
    }

    if (!tempDir.empty()) DeleteDirRecursive(tempDir);
    EnableWindow(ctx->dlg, TRUE);
    SetCursor(oldCursor);
    ctx->running = false;
    SetForegroundWindow(ctx->dlg);
}

static LRESULT CALLBACK MergeListProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto ctx = (MergeDlgCtx*)ref;
    if (msg == WM_DROPFILES) {
        HandleDrop(ctx, (HDROP)wp);
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == VK_DELETE) {
        RemoveSelected(h);
        return 0;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

static LRESULT CALLBACK MergeDlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto ctx = (MergeDlgCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        ctx = (MergeDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)ctx);
        ctx->dlg = h;
    }
    if (!ctx) return DefWindowProcW(h, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        HMENU bar = CreateMenu();
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, IDM_MERGE_CLEAR_ON_DROP, L"拖放时清空列表");
        AppendMenuW(menu, MF_STRING, IDM_MERGE_TIMESTAMP_NAME, L"时间戳命名");
        AppendMenuW(menu, MF_STRING, IDM_MERGE_CLEAR_TEMP, L"清空临时目录");
        HMENU naming = CreatePopupMenu();
        AppendMenuW(naming, MF_STRING, IDM_MERGE_NAME_TIME, L"时间戳");
        AppendMenuW(naming, MF_STRING, IDM_MERGE_NAME_FOLDER, L"分片所在文件夹名");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)naming, L"命名策略");
        AppendMenuW(menu, MF_STRING, IDM_MERGE_FORCE_CONCAT, L"强制使用concat");
        AppendMenuW(menu, MF_STRING, IDM_MERGE_RESORT, L"重新排序");
        AppendMenuW(bar, MF_POPUP, (UINT_PTR)menu, L"菜单");
        SetMenu(h, bar);
        UpdateMenuChecks(h);

        HFONT ui = ctx->uiFont ? ctx->uiFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        UINT dpi = ctx->dpi;
        auto S = [&](int v) { return ScaleForDpi(v, dpi); };
        HWND group = CreateWindowExW(0, L"BUTTON", L"解密配置", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            S(7), S(12), S(536), S(107), h, (HMENU)IDC_MERGE_GROUP, inst, nullptr);
        HWND keyLabel = CreateWindowExW(0, L"STATIC", L"KEY:", WS_CHILD | WS_VISIBLE | SS_LEFT,
            S(28), S(34), S(40), S(24), h, (HMENU)IDC_MERGE_KEY_LABEL, inst, nullptr);
        ctx->keyEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", g_merge.key.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(87), S(36), S(440), S(24), h, (HMENU)IDC_MERGE_KEY, inst, nullptr);
        HWND ivLabel = CreateWindowExW(0, L"STATIC", L"IV:", WS_CHILD | WS_VISIBLE | SS_LEFT,
            S(30), S(73), S(40), S(24), h, (HMENU)IDC_MERGE_IV_LABEL, inst, nullptr);
        ctx->ivEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", g_merge.iv.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(87), S(72), S(440), S(24), h, (HMENU)IDC_MERGE_IV, inst, nullptr);
        ctx->list = CreateWindowExW(WS_EX_CLIENTEDGE | WS_EX_ACCEPTFILES, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOINTEGRALHEIGHT | LBS_EXTENDEDSEL,
            S(7), S(130), S(536), S(232), h, (HMENU)IDC_MERGE_LIST, inst, nullptr);
        HWND clearBtn = CreateWindowExW(0, L"BUTTON", L"清空", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(6), S(372), S(80), S(40), h, (HMENU)IDC_MERGE_CLEAR, inst, nullptr);
        HWND minusBtn = CreateWindowExW(0, L"BUTTON", L"字-", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(95), S(372), S(40), S(40), h, (HMENU)IDC_MERGE_FONT_MINUS, inst, nullptr);
        HWND plusBtn = CreateWindowExW(0, L"BUTTON", L"字+", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(135), S(372), S(40), S(40), h, (HMENU)IDC_MERGE_FONT_PLUS, inst, nullptr);
        HWND okBtn = CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            S(463), S(372), S(80), S(40), h, (HMENU)IDC_MERGE_OK, inst, nullptr);

        for (HWND c : { group, keyLabel, ctx->keyEdit, ivLabel, ctx->ivEdit, clearBtn, minusBtn, plusBtn, okBtn }) {
            SendMessageW(c, WM_SETFONT, (WPARAM)ui, TRUE);
        }
        ApplyListFont(ctx);
        SetWindowSubclass(ctx->list, MergeListProc, 1, (DWORD_PTR)ctx);
        DragAcceptFiles(h, TRUE);
        DragAcceptFiles(ctx->list, TRUE);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        switch (id) {
        case IDC_MERGE_CLEAR: ClearList(ctx->list); return 0;
        case IDC_MERGE_OK: DoMerge(ctx); return 0;
        case IDC_MERGE_FONT_MINUS:
            g_merge.fontHeight = std::min(-10, g_merge.fontHeight + 2);
            ApplyListFont(ctx);
            return 0;
        case IDC_MERGE_FONT_PLUS:
            g_merge.fontHeight = std::max(-32, g_merge.fontHeight - 2);
            ApplyListFont(ctx);
            return 0;
        case IDM_MERGE_CLEAR_ON_DROP: g_merge.clearOnDrop = !g_merge.clearOnDrop; break;
        case IDM_MERGE_TIMESTAMP_NAME: g_merge.timestampName = !g_merge.timestampName; break;
        case IDM_MERGE_CLEAR_TEMP: ClearTempFiles(h); return 0;
        case IDM_MERGE_NAME_TIME: g_merge.folderStrategy = false; break;
        case IDM_MERGE_NAME_FOLDER: g_merge.folderStrategy = true; break;
        case IDM_MERGE_FORCE_CONCAT: g_merge.forceConcat = !g_merge.forceConcat; break;
        case IDM_MERGE_RESORT:
            g_merge.resort = !g_merge.resort;
            if (g_merge.resort) SortList(ctx->list);
            break;
        default: break;
        }
        UpdateMenuChecks(h);
        return 0;
    }
    case WM_DROPFILES:
        HandleDrop(ctx, (HDROP)wp);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_CLOSE:
        ctx->done = true;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g_merge.key = GetWindowTextStr(ctx->keyEdit);
        g_merge.iv = GetWindowTextStr(ctx->ivEdit);
        if (ctx->listFont) { DeleteObject(ctx->listFont); ctx->listFont = nullptr; }
        if (ctx->ownUiFont && ctx->uiFont) { DeleteObject(ctx->uiFont); ctx->uiFont = nullptr; }
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void ShowMergeAssistantDialog(HWND parent, HFONT font) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = MergeDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = kMergeClass;
        RegisterClassExW(&wc);
        registered = true;
    }

    MergeDlgCtx ctx;
    ctx.uiFont = font;
    ctx.dpi = GetLayoutDpiForWindowCompat(parent);
    if (!ctx.uiFont) {
        ctx.uiFont = CreateDpiFont(12, ctx.dpi);
        ctx.ownUiFont = true;
    }

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT wr{ 0, 0, ScaleForDpi(557, ctx.dpi), ScaleForDpi(413, ctx.dpi) };
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int wndW = wr.right - wr.left;
    int wndH = wr.bottom - wr.top + GetSystemMetrics(SM_CYMENU);
    RECT pr{};
    if (parent) GetWindowRect(parent, &pr);
    int x = pr.left + ((pr.right - pr.left) - wndW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - wndH) / 2;

    HWND dlg = CreateWindowExW(0, kMergeClass, L"合并助手", style, x, y, wndW, wndH,
        parent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!dlg) return;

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
    if (IsWindow(dlg)) DestroyWindow(dlg);
}

