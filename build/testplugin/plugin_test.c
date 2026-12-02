// 仅用于验证插件协议的测试插件（32 位，MSVC）
// 导出按序号 1（NONAME），与 host 的 GetProcAddress(MAKEINTRESOURCE(1)) 对应。
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static char g_out[8192];
static char g_json[2048];
static char g_b64[4096];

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

static int __stdcall CbStart(void) { return 1; }
static int __stdcall CbClose(void) { return 1; }

static int __stdcall CbM3U8(const char* url, const char* headers) {
    (void)headers;
    if (url && strstr(url, "xyyx")) {
        strcpy_s(g_out, sizeof(g_out), "http://127.0.0.1:18080/master.m3u8");
    } else {
        strcpy_s(g_out, sizeof(g_out), url ? url : "");
    }
    return (int)(intptr_t)g_out;
}

static int __stdcall CbTs(const char* url, const char* domain, const char* headers) {
    (void)domain; (void)headers;
    // 把 127.0.0.1 换成 localhost，证明“更改TS”被调用且结果生效
    const char* p = url ? strstr(url, "127.0.0.1") : NULL;
    if (p) {
        int prefix = (int)(p - url);
        strncpy_s(g_out, sizeof(g_out), url, prefix);
        strcat_s(g_out, sizeof(g_out), "localhost");
        strcat_s(g_out, sizeof(g_out), p + 9);
    } else {
        strcpy_s(g_out, sizeof(g_out), url ? url : "");
    }
    return (int)(intptr_t)g_out;
}

static int __stdcall CbKey(const char* url, const char* headers, const char* domain) {
    (void)headers; (void)domain;
    strcpy_s(g_out, sizeof(g_out), url ? url : "");
    return (int)(intptr_t)g_out;
}

static int __stdcall CbDecrypt(const char* path, const char* iv, const char* key) {
    (void)path; (void)iv; (void)key;
    return 0;
}

static void BuildInfo(void) {
    sprintf_s(g_json, sizeof(g_json),
        "{\"info\":\"dGVzdCBwbHVnaW4=\",\"url\":[\"xyyx\"],"
        "\"start\":\"%lu\",\"close\":\"%lu\",\"auth\":[\"m3u8\",\"ts\",\"key\",\"decrypt\"],"
        "\"m3u8\":\"%lu\",\"ts\":\"%lu\",\"key\":\"%lu\",\"decrypt\":\"%lu\"}",
        (unsigned long)(intptr_t)CbStart, (unsigned long)(intptr_t)CbClose,
        (unsigned long)(intptr_t)CbM3U8, (unsigned long)(intptr_t)CbTs,
        (unsigned long)(intptr_t)CbKey, (unsigned long)(intptr_t)CbDecrypt);
    B64(g_json, g_b64);
}

__declspec(dllexport) int __stdcall PluginInfo(void) {
    return (int)(intptr_t)g_b64;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    (void)h; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) BuildInfo();
    return TRUE;
}
