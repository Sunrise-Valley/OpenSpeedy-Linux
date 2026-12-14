# OpenSpeedy Linux

OpenSpeedy 的 Linux 移植版 —— 开源免费的游戏变速工具。

通过 LD_PRELOAD 机制拦截时间相关函数，按倍率缩放游戏内的时间感知，实现加速/减速效果。

与原版 [OpenSpeedy](https://github.com/game1024/OpenSpeedy) (Windows) 功能对等：
- Windows 版通过 MinHook 注入 DLL Hook 8 个 Win32 时间函数
- Linux 版通过 LD_PRELOAD 拦截 POSIX 时间函数

## 项目标识

| 项目 | 值 |
|---|---|
| 应用名称 | OpenSpeedy Linux |
| 应用 ID（app_id / StartupWMClass） | `io.github.sunrisevalley.OpenSpeedyLinux` |
| 桌面入口 | `io.github.sunrisevalley.OpenSpeedyLinux.desktop` |
| 配置目录 | `~/.config/openspeedy-linux/` |
| 预加载库 | `libopenspeedy.so` |
| 共享内存 | `/dev/shm/openspeedy_shm` |
| 仓库地址 | https://github.com/Sunrise-Valley/OpenSpeedy-Linux |

## 界面截图

| 变速与进程列表 | 进程加速开关 |
|---|---|
| ![变速与进程列表](docs/screenshots/speed.png) | ![进程加速开关](docs/screenshots/process.png) |
| 设置与诊断日志 | 关于 |
| ![设置与诊断日志](docs/screenshots/settings.png) | ![关于](docs/screenshots/about.png) |
| 深色主题 | 日志查看器 |
| ![深色主题](docs/screenshots/dark.png) | ![日志查看器](docs/screenshots/logs.png) |

## 原理

```
┌─────────────┐     ┌──────────────────┐     ┌──────────────┐
│  speedctl   │────▶│  共享内存 (SHM)   │◀────│  目标进程     │
│  (控制器)    │     │ /dev/shm/        │     │  LD_PRELOAD  │
└─────────────┘     │  openspeedy_shm  │     │ libopenspeedy│
                    │ multiplier/enable│     │ 拦截时间函数  │
                    └──────────────────┘     └──────────────┘
```

- **共享内存**: `/dev/shm/openspeedy_shm` (POSIX `shm_open`)
- **拦截方式**: `dlsym(RTLD_NEXT)` 获取原始函数指针
- **时间缩放**: 仅缩放 `CLOCK_MONOTONIC*`，不动 `CLOCK_REALTIME`
- **动态生效**: 修改倍率立即作用于已运行的被注入进程
- **时钟连续**: 运行时改变倍率或重置时，虚拟单调时钟保持连续不回跳
- **并发安全**: 共享内存使用 seqlock 协议，库内部无锁读取、线程安全

## 安装

```bash
git clone git@github.com:Sunrise-Valley/OpenSpeedy-Linux.git
cd OpenSpeedy-Linux
make

# 安装到系统（默认 /usr/local）
sudo make install
# 或安装到用户目录（无需 root）
INSTALL_DIR=$HOME/.local make install

# 打包发布文件（生成 /tmp/openspeedy-release/openspeedy-linux-v0.6.2.tar.gz）
make release

# 构建便携版单文件可执行程序（AppImage）
make appimage   # 或 make portable
```

`make install` 会安装：
- 可执行文件：`speedctl`、`openspeedy`、`openspeedy-gui`
- 动态库：`libopenspeedy.so`
- 桌面入口：`io.github.sunrisevalley.OpenSpeedyLinux.desktop`
- 应用图标：`io.github.sunrisevalley.OpenSpeedyLinux.svg`

依赖: `gcc`, `make`, glibc（`librt`, `libdl`, `libpthread`, `libm`）
GUI 额外依赖: `python3`, `python3-gi`, GTK 3，建议安装 `librsvg2-common`（图标渲染）

## 便携版（AppImage）

发布页提供单文件可执行程序 `OpenSpeedy-Linux-0.6.2-x86_64.AppImage`，无需安装：

```bash
chmod +x OpenSpeedy-Linux-0.6.2-x86_64.AppImage
./OpenSpeedy-Linux-0.6.2-x86_64.AppImage
```

也可以从源码构建：

```bash
make appimage        # 输出 build/OpenSpeedy-Linux-0.6.2-x86_64.AppImage
```

- 内置 `libopenspeedy.so`、`speedctl`、`openspeedy` 启动器、GUI 脚本、图标、桌面入口和版本信息
- 运行依赖宿主系统提供 `python3` + `python3-gi` + GTK 3 + GdkPixbuf（建议安装 `librsvg2-common`）
- 如果系统没有 FUSE / `libfuse2`，可用提取模式运行：
  ```bash
  APPIMAGE_EXTRACT_AND_RUN=1 ./OpenSpeedy-Linux-0.6.2-x86_64.AppImage
  # 或
  ./OpenSpeedy-Linux-0.6.2-x86_64.AppImage --appimage-extract-and-run
  ```

## 日志

图形界面会把启动环境、倍率切换、进程开关、设置变更、外部状态变化和异常记录到：

```
~/.local/state/openspeedy-linux/openspeedy-gui.log
```

日志自动轮转（单文件 512 KB，保留 3 个历史文件），可在界面中通过
**设置 → 诊断日志 → 查看日志 / 打开目录**、**关于 → 查看日志** 或托盘菜单查看，
也可以在「关于」中复制包含日志路径的软件信息。详细设计见 [docs/Logging.md](docs/Logging.md)。

## 使用

### 图形界面（推荐）

```bash
# 安装后可运行
openspeedy-gui

# 或直接运行
./gui/openspeedy-gui
```

界面与原版 OpenSpeedy 对齐：

- 🎨 自定义标题栏：系统版本、CPU / RAM 环形监控、Bridge 状态徽章、窗口控制
- 🧭 左侧导航：变速 / 设置 / 关于，底部浅色 / 深色主题切换
- 🎚️ 速度倍率卡片：对数滑块（0.001x ~ 1000x）、点击数值直接输入、`原速` 复位
- 📋 进程列表：PID、进程名称与命令行、架构徽章、内存占用、加速开关与实时搜索（未预加载进程支持「重启并加速」）
- ⚙️ 设置页：开机自启、静默启动、关闭隐藏到托盘、显示系统进程
- 📝 诊断日志：自动轮转日志文件 + 内置日志查看器（详见 [docs/Logging.md](docs/Logging.md)）
- 📌 系统托盘 + 开机自启

### 命令行

```bash
# 查看状态
./build/speedctl status

# 设置 2 倍速
./build/speedctl set 2.0

# 对目标程序应用变速（需在启动前设置 LD_PRELOAD）
LD_PRELOAD=./build/libopenspeedy.so ./your_game

# 或使用 run 子命令（自动设置 LD_PRELOAD 路径）
./build/speedctl run ./your_game

# 一键启动脚本（安装后为 openspeedy <倍率> <程序>）
./gui/openspeedy 2.0 ./your_game

# 禁用变速（保持当前倍率）
./build/speedctl off

# 恢复原速
./build/speedctl reset

# 运行测试
make test
```

> 注意：LD_PRELOAD 只对**新启动**的进程生效，无法附加到已经在运行的游戏。
> 先设置倍率或直接使用 `speedctl run` / `openspeedy <倍率> <程序>` 启动。
> 启动后仍可随时用 `speedctl set` 或 GUI 动态调整倍率。

对于已经在运行、未通过 LD_PRELOAD 启动的**当前用户普通进程**，可以在进程列表开关弹出的窗口中点击
**「重启并加速」**：程序会保存原进程的命令行、工作目录和环境变量，确认后结束旧进程，并以当前倍率重新启动它。
该操作会丢失未保存的进度（需要二次确认），且出于安全考虑不支持系统进程、其他用户进程和 OpenSpeedy 自身。

### 倍率范围

支持 `0.001x ~ 1000x`（对数滑块，1x 为原速），超出范围会被拒绝。

## 拦截函数

| 函数 | 策略 |
|---|---|
| `clock_gettime(CLOCK_MONOTONIC*)` | 按倍率缩放返回值 |
| `clock_gettime(CLOCK_REALTIME)` | 透传（不缩放墙钟） |
| `gettimeofday` | 不拦截，直接透传 |
| `time` | 不拦截，直接透传 |
| `sleep` | 按倍率缩短/延长睡眠时间 |
| `usleep` | 按倍率缩短/延长睡眠时间 |
| `nanosleep` | 按倍率缩放，中断时剩余时间换算回虚拟时间 |
| `clock_nanosleep` | 相对/绝对 (MONOTONIC) 超时均按虚拟时钟换算 |
| `poll` / `ppoll` | 按倍率缩放 timeout |
| `select` | 按倍率缩放 timeout 并回写虚拟剩余时间 |
| `epoll_wait` / `epoll_pwait` / `epoll_pwait2` | 按倍率缩放 timeout |

详见 [docs/Hooked-Functions.md](docs/Hooked-Functions.md)

## 测试

```bash
make test
```

测试套件覆盖：
- 无变速基线（1.0x）
- 2x 与 0.5x 下所有拦截函数的虚拟/真实耗时验证
- 运行时动态切换倍率/关闭/重置的时钟连续性（不回跳）
- `speedctl run` 与参数校验

单项测试程序：

```bash
# 无变速：sleep(2) = 2s
./build/test_sleep

# 2倍速：sleep(2) 实际睡 1s，虚拟时钟推进 2s
./build/speedctl set 2.0
LD_PRELOAD=./build/libopenspeedy.so ./build/test_sleep

# 验证 MONOTONIC vs REALTIME 行为
LD_PRELOAD=./build/libopenspeedy.so ./build/test_time
./build/speedctl reset
```

## 注意事项

- 仅用于学习和研究目的
- 部分网游有反作弊系统，使用可能导致封号
- 过度加速可能导致游戏物理引擎异常或崩溃
- 不建议在竞技类网游中使用
- 仅支持 x86_64 Linux，需要 glibc

## 许可证

GNU GPL v3 — 与原版 OpenSpeedy 保持一致，见 [LICENSE](LICENSE)
