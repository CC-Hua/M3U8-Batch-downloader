# M3U8 批量下载器 重制版

按原版 `M3U8批量下载器【by:逍遥一仙】V1.4.8` 的操作习惯和下载流程重写的 C++17 / Win32 版本。主程序为原生 x64，插件宿主为 32 位；不依赖 .NET、Python 或 VC++ 运行库。

当前版本：`v0.0.35`

## 功能概览

- M3U8 主列表/媒体列表、相对地址、重定向、AES-128、KEY/IV、`#EXT-X-MAP`、`#EXT-X-BYTERANGE`、独立音轨和手动码流。
- aria2 优先、WinHTTP 回退；支持分片并发、重试、Range、限速和真实速度统计。
- 预合并直出 MP4、FFmpeg 回退、concat/TS/RAW、合并助手和后置处理。
- 队列/失败队列、暂停与续跑、完成后关机/睡眠、HTTP API。
- `.dxy` 插件加载，以及解析地址、更改 TS、处理 KEY、解码、初始化和卸载基础事件。
- 32 位 `plugin_host.exe` 承载旧插件，主程序不直接加载 32 位 DLL。

## 仓库内容

```text
src/                主程序 C++ 源码
res/                图标、清单、资源位图
plugin_host/        32 位插件宿主源码与构建脚本
plugin_sdk/         插件原生接口头文件
build/              构建与打包脚本、测试插件
Makefile            MinGW 构建入口
CHANGELOG.md        更新日志（对齐度与新增功能两章）
功能对比清单.md      与原版的功能对比
M3U8 批量下载器 重制版说明.md
```

`ffmpeg.exe`、`aria2c.exe`、发布 exe、release zip 和运行缓存不提交到 Git；完整运行依赖见 GitHub Releases 中的发布包。

## 构建

环境：

- Windows 10/11 x64
- MinGW-w64 GCC 8.1 x64
- PowerShell 7 或 Windows PowerShell 5.1

默认工具链路径为 `D:\Program Files (x86)\mingw64`。如果路径不同，修改 `Makefile` 或调用 `build\build.ps1 -Mingw <路径>`。

插件宿主 `plugin_host\build.bat` 使用 Visual Studio 2022 BuildTools 的 32 位 MSVC 编译；如路径不同，修改批处理中的 `vcvars32.bat`。

```powershell
cd M3U8-Batch-downloader
.\build\build.ps1
```

主程序输出到 `dist\M3U8_Rewrite_v0.0.35.exe`，插件宿主输出到 `plugin_host\plugin_host.exe`。

打包：

```powershell
.\build\package.ps1
```

`package.ps1` 会校验主程序版本、PE 架构、FFmpeg/aria2 的体积与 SHA256、FFmpeg 版本，以及发布包 12 项条目。默认从 `E:\Program Files\M3U8` 读取原版 FFmpeg/aria2；如路径不同，修改脚本顶部的 `$FFmpegSource` 和 `$aria`。

## 更新日志

程序内“更新日志”和 [`CHANGELOG.md`](CHANGELOG.md) 只保留：

- 重制版与原版的对齐度
- 重制版新增的功能介绍

版本历史由项目维护者按需安排，不在程序内展示。

## 发布

发布包包含主程序、`plugin_host.exe`、`ffmpeg.exe`、`aria2c.exe`、配置文件和空目录，具体校验值见 Release 附件中的 `SHA256SUMS_v0.0.35.txt`。

## 说明

本项目按原版行为进行兼容性重写，仅用于学习、研究和自有环境维护；原版程序、名称及相关素材版权归原作者所有。
