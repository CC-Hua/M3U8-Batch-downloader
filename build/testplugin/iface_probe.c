// 插件接口探针：在原始 M3U8 中记录 option 收到的接口指针与对象/虚表内容。
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

static char g_out[8192];
static char g_json[4096];
static char g_b64[8192];
static char g_url[2048];

static void LogLine(const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(buf);
    HANDLE h = CreateFileA("C:\\Temp\\m3u8re\\iface_probe.log",
        FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        SetFilePointer(h, 0, NULL, FILE_END);
        WriteFile(h, buf, (DWORD)n, &w, NULL);
        CloseHandle(h);
    }
}

static int B64(const char* in, char* out) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int v = 0, vb = -6, n = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p; ++p) {
        v = (v << 8) + *p;
        vb += 8;
        while (vb >= 0) { out[n++] = t[(v >> vb) & 0x3F]; vb -= 6; }
    }
    if (vb > -6) out[n++] = t[((v << 8) >> (vb + 8)) & 0x3F];
    while (n % 4) out[n++] = '=';
    out[n] = 0;
    return n;
}

static int __stdcall CbStart(void) { LogLine("start()\n"); return 1; }
static int __stdcall CbClose(void) { LogLine("close()\n"); return 1; }

static int __stdcall CbM3U8(const char* url, const char* headers) {
    LogLine("m3u8(url=%p, headers=%p) url=%s\n", url, headers, url ? url : "(null)");
    strcpy_s(g_out, sizeof(g_out), url ? url : "");
    return (int)(intptr_t)g_out;
}

static int __stdcall CbTs(const char* url, const char* domain, const char* headers) {
    LogLine("ts(url=%p, domain=%p, headers=%p) url=%s\n", url, domain, headers, url ? url : "(null)");
    strcpy_s(g_out, sizeof(g_out), url ? url : "");
    return (int)(intptr_t)g_out;
}

static int __stdcall CbKey(const char* url, const char* headers, const char* domain) {
    LogLine("key(url=%p, headers=%p, domain=%p) url=%s\n", url, headers, domain, url ? url : "(null)");
    strcpy_s(g_out, sizeof(g_out), url ? url : "");
    return (int)(intptr_t)g_out;
}

static int __stdcall CbDecrypt(const char* path, const char* iv, const char* key) {
    LogLine("decrypt(path=%p, iv=%p, key=%p)\n", path, iv, key);
    return 0;
}

static void DumpPtr(const char* tag, const void* p, int count) {
    LogLine("%s ptr=%p\n", tag, p);
    __try {
        const uint32_t* d = (const uint32_t*)p;
        for (int i = 0; i < count; ++i) {
            LogLine("  [%s+0x%03X] = %08X\n", tag, i * 4, d[i]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LogLine("  %s dump exception %08X\n", tag, GetExceptionCode());
    }
}

static int __stdcall CbOption(void* iface) {
    LogLine("==== option(iface=%p) ====\n", iface);
    DumpPtr("iface", iface, 32);
    if (iface) {
        __try {
            const uint32_t* obj = (const uint32_t*)iface;
            uint32_t vt = obj[0];
            LogLine("vtable=%08X\n", vt);
            DumpPtr("vt", (const void*)(uintptr_t)vt, 128);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            LogLine("vtable dump exception %08X\n", GetExceptionCode());
        }
    }
    LogLine("==== option end ====\n");
    return 1;
}

static int __stdcall CbMenu(void) {
    LogLine("==== menu() called ====\n");
    return 1;
}

static void BuildInfo(void) {
    sprintf_s(g_json, sizeof(g_json),
        "{\"info\":\"aWZhY2UgcHJvYmU=\",\"url\":[\"xyyx\"],"
        "\"start\":\"%lu\",\"close\":\"%lu\",\"auth\":[\"option\",\"menu\",\"m3u8\",\"ts\",\"key\",\"decrypt\"],"
        "\"option\":\"%lu\",\"menu\":\"%lu\",\"m3u8\":\"%lu\",\"ts\":\"%lu\",\"key\":\"%lu\",\"decrypt\":\"%lu\"}",
        (unsigned long)(uintptr_t)CbStart, (unsigned long)(uintptr_t)CbClose,
        (unsigned long)(uintptr_t)CbOption, (unsigned long)(uintptr_t)CbMenu,
        (unsigned long)(uintptr_t)CbM3U8, (unsigned long)(uintptr_t)CbTs,
        (unsigned long)(uintptr_t)CbKey, (unsigned long)(uintptr_t)CbDecrypt);
    B64(g_json, g_b64);
}

__declspec(dllexport) int __stdcall PluginInfo(void) {
    return (int)(uintptr_t)g_b64;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    (void)h; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        LogLine("DllMain attach\n");
        BuildInfo();
    }
    return TRUE;
}
