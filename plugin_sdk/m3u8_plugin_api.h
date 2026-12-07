#pragma once
// M3U8_Rewrite 插件原生接口（v2）
// 易语言旧版增强接口是 EasyLanguage 对象/虚表 ABI，重制版的 32 位宿主
// 不再复刻该对象布局；新插件通过下面的纯 C 接口与宿主交互。
#include <stdint.h>

#define M3U8_PLUGIN_API_VERSION 2

typedef struct M3U8HostApi {
    uint32_t size;       // sizeof(M3U8HostApi)
    uint32_t version;    // M3U8_PLUGIN_API_VERSION

    // level: 0=普通, 1=警告, 2=错误；msg 可为 GBK 或 UTF-8，宿主自动识别。
    int (__stdcall* log)(int level, const char* msg);

    // 向主程序添加任务；url/name/headers 可为 GBK 或 UTF-8，headers 可为空。
    // 返回 1 表示已提交。
    int (__stdcall* add_task)(const char* url, const char* name, const char* headers);

    const char* (__stdcall* get_version)();  // 主程序版本，如 "0.0.40"
    const char* (__stdcall* get_proxy)();    // 当前代理，空串表示直连

    // 注册插件菜单项；id 为插件自定义编号（<=0 时由宿主分配）。
    // 返回最终使用的编号。
    int (__stdcall* add_menu)(const char* text, int id);
} M3U8HostApi;

// 插件信息 JSON 中增加 "api":"2" 后，宿主会调用：
//   int __stdcall PluginOption(M3U8HostApi* api);
//   void __stdcall PluginMenu(void);
//   int __stdcall PluginMenuAction(int id);
// 插件需要在 PluginInfo 返回的 JSON 中提供 option/menu/menu_action 的十进制地址。


