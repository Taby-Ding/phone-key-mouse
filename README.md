# 随身键鼠 · phone-key-mouse

> Windows 局域网手机键鼠遥控 · 原生 C / Win32 · 单文件 exe · 无外部运行时依赖

[![Build](https://github.com/Taby-Ding/phone-key-mouse/actions/workflows/build.yml/badge.svg)](https://github.com/Taby-Ding/phone-key-mouse/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/Taby-Ding/phone-key-mouse)](https://github.com/Taby-Ding/phone-key-mouse/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

<p align="center">
  <img src="screenshot-tray.png" alt="托盘二维码窗口" width="340">
  <img src="screenshot-phone.png" alt="手机遥控页" width="260">
</p>

## 这是什么

在 Windows 电脑上运行一个小程序，它会启动一个局域网 HTTP 服务并在托盘显示二维码。手机扫码用浏览器打开遥控页，就能把手机变成电脑的键盘 / 鼠标 / 触控板 / 文件传输工具。

- **单文件 exe**：C + Win32 API + 内嵌静态 CRT，不依赖 .NET、不依赖 Node、不依赖浏览器
- **体积小**：约 350 KB（-O2 -Os -s）
- **零安装**：双击运行，二维码窗口自动弹出
- **手机端**：任意现代浏览器（Chrome / Edge / Safari / 微信内置浏览器 / 夸克 / 小米浏览器等），无需装 App

## 快速开始

1. 从 [Releases](https://github.com/Taby-Ding/phone-key-mouse/releases/latest) 下载程序（文件名 `SuiShenJianShu.exe`，下载按钮显示为「随身键鼠.exe」，是同一个文件）
2. 双击运行，托盘出现图标，二维码窗口自动弹出
3. 手机相机扫码 → 浏览器打开遥控页 → 自动配对
4. 配对凭证保存在 exe 同目录 `config.txt`，下次自动识别；二维码截图只要 IP 不变长期有效

托盘菜单：显示二维码 / 重载万能键配置 / 退出。

## 核心功能

- **键盘输入**：直接打字、万能键（修饰键组合）、媒体键、方向键、系统键
- **鼠标**：触摸板、左右键、滚轮、双指捏合缩放、拖动
- **剪贴板**：双向同步（手机复制 → 电脑粘贴，电脑复制 → 手机粘贴）
- **文件传输**：电脑 → 手机（浏览器下载，支持断点续传、令牌可重复使用）；手机 → 电脑（POST 上传，自动弹另存为）
- **电源控制**：锁定 / 睡眠 / 重启 / 关机，需要二次确认
- **屏幕投屏**：低帧率 MJPEG 视图，用于远程查看

## 安全边界

- HTTP 服务只接受 `127.0.0.1` 与 `192.168 / 10 / 172.16–31` 私网来源，公网一律 **403**
- 一机一令牌（32 位十六进制），设备白名单，最多 8 台
- 文件传输只取文件名，防目录穿越
- 键鼠注入作用于当前前台窗口

## 手机端手势速查

| 操作 | 效果 |
|------|------|
| 单指滑动 | 移动光标 |
| 单指轻点 | 左键单击 |
| 单指长按 | 右键单击 |
| 按住「左键」滑动 | 按住左键拖动 |
| 双指上/下滑 | 页面滚动 |
| 双指捏合 | 缩放（Ctrl + 滚轮） |

## 从源码构建

依赖：MinGW-w64（`gcc` + `windres`），Windows 10/11。

```bash
# Windows / Git Bash
export GCC_PATH="/path/to/mingw64/bin/gcc.exe"
bash build_mingw.sh
# 产物：随身键鼠.exe
```

推送 `main` 或打 `v*` tag 时，GitHub Actions 会自动构建（见 [.github/workflows/build.yml](.github/workflows/build.yml)）。打 tag 还会自动创建 Release 并挂上 exe。

## 协议测试

```bash
gcc -DREMOTE_CONTROL_TEST=1 -DUNICODE -D_UNICODE -Ilib \
    tests/protocol_test.c src/wsock.c src/sha1.c src/input.c \
    src/power.c src/clipboard.c src/filexfer.c src/config.c \
    src/app_res.c -o tests/protocol_test.exe \
    -lws2_32 -liphlpapi -lshell32 -luser32 -lkernel32 \
    -lcomdlg32 -lgdi32 -ladvapi32 -lpowrprof -lbcrypt
tests/protocol_test.exe
```

覆盖：25 MB HTTP 下载、Range 续传（206）、令牌重复使用、WebSocket 分块下载与确认、25 MB 上传落盘。

## 源码结构

| 文件 | 说明 |
|------|------|
| `src/main.c` | 入口、单实例互斥 |
| `src/server.c` | HTTP + WebSocket 服务，路由分发 |
| `src/wsock.c` | WebSocket 帧协议实现 |
| `src/input.c` | 键鼠注入（SendInput） |
| `src/power.c` | 电源控制 |
| `src/clipboard.c` | 剪贴板读写 |
| `src/filexfer.c` | 文件上传 / 下载状态机 |
| `src/config.c` | 配对凭证与设备白名单 |
| `src/tray.c` | 托盘图标与二维码窗口 |
| `src/app_res.c` | 内嵌手机页 HTML（由 `ui_new.html` 生成） |
| `src/strdefs.h` | 托盘界面中文字符串（UTF-16 编码数组） |
| `ui_new.html` | 手机页源文件 |
| `lib/qrcodegen.c` | QR 码生成（Nayuki 库） |

## 已知限制

- 仅支持 Windows（使用了 Win32 API 和 SendInput）
- 局域网使用，需要同一 WiFi
- 屏幕投屏为低帧率 MJPEG，适合远程查看，不适合看视频
- 浏览器安全限制下，部分手势（如三指）不可用

## License

[MIT](LICENSE) © Taby-Ding
