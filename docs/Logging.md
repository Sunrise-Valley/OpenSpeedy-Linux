# 日志设计（OpenSpeedy Linux）

OpenSpeedy Linux 的图形界面内置诊断日志，用于排查启动失败、倍率切换、自启动配置、
进程开关以及共享内存通信等问题。

核心拦截库 `libopenspeedy.so` 位于 `clock_gettime` 等热路径上，**不写日志**以避免性能损耗；
日志集中在图形界面（以及帮助排查 GUI 与核心库之间共享内存状态的变化）中记录。

## 日志位置

遵循 XDG Base Directory 规范：

```
${XDG_STATE_HOME:-~/.local/state}/openspeedy-linux/openspeedy-gui.log
```

默认路径：`~/.local/state/openspeedy-linux/openspeedy-gui.log`

- 日志目录权限为 `0700`，仅当前用户可访问
- 单个日志文件上限 **512 KB**，自动轮转并保留 **3** 个历史文件
  （`openspeedy-gui.log.1` ~ `.3`）
- 文件追加写入；线程安全（Python `logging.handlers.RotatingFileHandler`）

## 日志格式

```
YYYY-MM-DD HH:MM:SS [LEVEL] message
```

示例：

```
2026-12-15 00:50:09 [INFO] ================================================================
2026-12-15 00:50:09 [INFO] OpenSpeedy Linux 0.6.2 starting (pid=43628, hidden=True)
2026-12-15 00:50:09 [INFO] app_id=io.github.sunrisevalley.OpenSpeedyLinux os=Debian GNU/Linux ... python=3.14.7 gtk=3.24.52
2026-12-15 00:50:09 [INFO] config_dir=~/.config/openspeedy-linux log_file=~/.local/state/openspeedy-linux/openspeedy-gui.log
2026-12-15 00:50:09 [INFO] library=/tmp/.mount_.../usr/lib/libopenspeedy.so speedctl=/tmp/.mount_.../usr/bin/speedctl
2026-12-15 00:50:09 [INFO] initial speed state: 1.000x (inactive)
2026-12-15 00:50:10 [INFO] speed changed: 2.000x (active) source=slider
2026-12-15 00:50:10 [INFO] speed changed: 0.500x (active) source=entry
```

## 记录的事件

| 类别 | 示例 / 说明 |
|---|---|
| 启动环境 | 版本、PID、是否静默启动、App ID、系统版本、Python / GTK 版本、配置路径、日志路径、解析到的 `libopenspeedy.so` / `speedctl` 路径 |
| 倍率切换 | `speed changed: <倍率>x (active/inactive) source=<来源>`<br>来源：`slider` / `entry` / `reset-button` / `process-toggle` / `api` |
| 滑块拖动 | 300 ms 防抖，仅在停止拖动后记录最终倍率，避免日志刷屏 |
| 进程开关 | 预加载进程启用/暂停、倍率保留值；未预加载进程弹出启动提示、复制启动命令 |
| 重启并加速 | 记录准备失败原因、用户确认/取消、旧进程终止与新进程 PID（`restart & accelerate: old_pid=... new_pid=...`）以及失败信息 |
| 外部状态 | 检测到 `speedctl` 等外部程序修改共享内存倍率时记录 `external speed state changed` |
| 设置变更 | 主题切换、开机自启动、静默启动、关闭隐藏到托盘、显示系统进程 |
| 窗口/托盘 | 隐藏到托盘、退出；系统托盘不可用时记录 warning |
| 异常 | 未捕获的主线程 / 子线程异常、共享内存写入失败、自启动文件写入失败、进程扫描失败等（含 traceback） |

隐私说明：日志只记录应用状态、进程名与 PID 等诊断信息，不记录进程命令行参数、游戏画面或用户文件内容。

## 在界面中查看

- **设置 → 诊断日志**：显示日志路径，提供「查看日志」「打开目录」
- **关于 → 查看日志**：直接打开日志查看器
- **托盘菜单**：查看日志 / 打开日志目录
- **日志查看器**：
  - 显示最近 2000 行日志
  - 刷新（读取最新内容）
  - 复制全部
  - 打开日志所在目录
- **关于 → 复制软件信息**：包含版本、App ID、系统与日志路径，方便附加到问题报告

## 命令行排查

```bash
# 实时查看日志
tail -f ~/.local/state/openspeedy-linux/openspeedy-gui.log

# 指定状态目录（沙盒测试 / 便携环境）
XDG_STATE_HOME=/tmp/state ./build/OpenSpeedy-Linux-0.6.2-x86_64.AppImage

# 查看目录内容与轮转文件
ls -lh ~/.local/state/openspeedy-linux/
```

如果日志文件不存在，通常表示 GUI 尚未启动成功（例如缺少 `python3-gi` / GTK 3）。
AppImage 的 `AppRun` 会在缺少运行依赖时给出明确错误提示（有 `zenity` / `kdialog` 时弹窗提示）。
