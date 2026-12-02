// 验证重制版插件原生接口的最小 32 位插件。
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include "../plugin_sdk/m3u8_plugin_api.h"

static M3U8HostApi* g_api = NULL;
static char g_json[2048];
static char g_b64[4096];

static int B64(const char* in, char* out) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int v = 0, vb = -6, n = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p; ++p) {
        v = (v << 8) + *p; vb += 8;
        while (vb >= 0) { out[n++] = t[(v >> vb) & 0x3F]; vb -= 6; }
    }
    if (vb > -6) out[n++] = t[((v << 8) >> (vb + 8)) & 0x3F];
    while (n % 4) out[n++] = '=';
    out[n] = 0;
    return n;
}

static int __stdcall PluginStart(void) { return 1; }
static int __stdcall PluginClose(void) { return 1; }
static int __stdcall PluginOption(M3U8HostApi* api) {
    g_api = api;
    if (api && api->log) api->log(0, "api option ok");
    return 1;
}
static void __stdcall PluginMenu(void) {
    if (g_api && g_api->add_menu) {
        g_api->add_menu("测试菜单A", 1);
        g_api->add_menu("测试菜单B", 2);
    }
}
static int __stdcall PluginMenuAction(int id) {
    if (g_api && g_api->log) g_api->log(0, id == 1 ? "action A" : "action B");
    if (id == 1 && g_api && g_api->add_task) g_api->add_task("http://127.0.0.1:18099/test.m3u8", "插件添加任务", "");
    return 1;
}
static int __stdcall PluginM3U8(const char* url, const char* headers) {
    (void)headers;
    static char out[2048];
    strcpy_s(out, sizeof(out), url ? url : "");
    return (int)(intptr_t)out;
}

static void BuildInfo(void) {
    sprintf_s(g_json, sizeof(g_json),
        "{\"info\":\"YXBpIHRlc3Q=\",\"url\":[\"apitest\"],"
        "\"api\":\"2\",\"auth\":[\"option\",\"menu\"],\"start\":\"%lu\",\"close\":\"%lu\",\"option\":\"%lu\","
        "\"menu\":\"%lu\",\"menu_action\":\"%lu\",\"m3u8\":\"%lu\"}",
        (unsigned long)(uintptr_t)PluginStart, (unsigned long)(uintptr_t)PluginClose,
        (unsigned long)(uintptr_t)PluginOption, (unsigned long)(uintptr_t)PluginMenu,
        (unsigned long)(uintptr_t)PluginMenuAction, (unsigned long)(uintptr_t)PluginM3U8);
    B64(g_json, g_b64);
}

__declspec(dllexport) int __stdcall PluginInfo(void) { return (int)(uintptr_t)g_b64; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    (void)h; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) BuildInfo();
    return TRUE;
}
