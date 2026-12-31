# ymlauncher — V833 阿尔法蛋 T10 的 LVGL Launcher

面向全志 V833 / sun8iw21、Tina Linux 4.9 的阿尔法蛋 T10 词典笔。工程从面向同方案 Q3（240×240 方屏）的 LVGL 8.2 项目移植而来，现已适配 T10 的 960×240 横向可视区域、`hyn_ts` 触摸屏、原版 rootfs 下的开机自启、自动 ADB 与 T 键切换。

![T10 实机主界面（由 framebuffer 还原）](docs/images/launcher-960x240.png)

> 源码实际版本是 **LVGL 8.2**，没有升级到 LVGL 9。运行截图为 960×240 横向视角；T10 物理屏幕是 240×960，系统默认竖持为原厂工厂模式界面。

## 当前状态

- **显示**：T10 framebuffer 为 480×960、32 bpp，虚拟高度 1920 表示两块硬件缓冲；实际面板只显示原始缓冲中间 240 列。驱动用软件旋转把 LVGL 的 960×240 正向画面映射到可见区，保持硬件 `rotate=0`，不依赖 G2D。
- **防撕裂**：双 framebuffer 整帧翻页。LVGL 只绘制到离屏 back，一帧最后一次 flush 才 `FBIOPAN_DISPLAY`，下一帧交换前后台；慢滑/快滑实机确认无撕裂。
- **触摸**：`/dev/input/event0`（`hyn_ts`），映射为 `逻辑X=raw_y，逻辑Y=raw_x`。managed 模式独占 grab，切换回原厂时由退出自动释放，不把 Launcher 的触摸回放给原厂。
- **主界面**：960×240 两行三列磁贴，状态栏显示时间、电量、电压。`Stock Firmware` 磁贴交给 ymd 恢复原厂，不重启。
- **开机监督入口**：使用当前**原版 rootfs** 的 `/etc/init.d/robotd` 本来就有的 `/mnt/app/run_before.sh` 调用点；只新增可写 `/mnt/app` 下的脚本和 `ymd 1.6`，不改 rootfs、不替换厂商库或 `robot_run`。不再沿用 Q3 改版 rootfs 的 `startup.sh` 路线。
- **启动先保持原厂**：ymd 不冻结 `robot_run`、不启动 demo；原厂程序/触摸正常运行。ymd 常驻 STOCK、独占 T 键并在后台异步看护 USB/ADB。
- **手势进入 Launcher（3秒内5下T）**：STOCK 下仅计数被接受的 T 下降沿，快速连按去抖 80ms，第 5 下使首按起 ≤3000ms 才进入；1–4 下不改变界面。Launcher 内按 1 下 T 或点 `Stock Firmware` 立即回原厂。实测真实快速按压间隔约120–244ms，旧300ms会把每两下吃掉一下，v1.6 已修正。
- **完全离线可切换（关键修复）**：主循环启动即处理 event2，不等待 USB；本地就绪只看原厂 robot_run + S99usb 连续存在3秒，`enter_launcher()` 不再要求 adbd/gadget。v1.6 在**拔线**以及**不插线彻底重启**后均实测 4下不进、第5下进、1下回，全程无 ADB。原 v1.4 的同步门控已删除。
- **有线时自动 ADB**：后台 `service_adb()` 只在 `/sys/class/power_supply/usb/online=1` 工作；原厂冷启动短暂 ADB→UVC，UVC 稳定2s后调用原厂 `/mnt/app/firmware/tools/set_usb_mode adb_on` 切回 ADB-only，稳定3s记录 ready。v1.6 有线冷启动自动出现 ADB；离线冷启动后插回线也会自动恢复；拔线时不跑厂商 USB 助手、不阻塞本地切换。
- **ADB 常驻**：managed Launcher 不进入 Q3 的 `mem` 深睡；只保留电源键的 LCD 灭/亮。Launcher 在前台超过 128 秒时主机 ADB 仍在线；v1.6 默认原厂与插回后有线上均正常。
- **故障安全**：独立看门狗经 pipe 感知 ymd 意外死亡，恢复落盘快照并 SIGCONT 原厂；已实测 SIGTERM/SIGKILL demo、SIGKILL ymd 后均恢复原厂，快照前后 framebuffer SHA256 一致。
- **可持久停用/回滚**：`restore-stock.ps1` 停止 ymd、恢复原厂并移走开机钩子；不刷机。完整恢复原厂 UVC 启动方式再正常重启一次。

详细硬件实测、坐标映射和翻页时序见 [docs/PORTING_T10.md](docs/PORTING_T10.md)。自启/ADB/T 键原理、实测时序、故障安全和回滚见 **[docs/AUTOSTART_T10.md](docs/AUTOSTART_T10.md)**。

## 目录

```text
platform/t10_fb.c        T10 显示：软件旋转 + 双缓冲整帧翻页
platform/t10_input.c     T10 hyn_ts 触摸读取、坐标换算与 managed grab
pages/page_main.c        960×240 横屏主界面
main.c                   LVGL 初始化、页面入口、managed/信号退出
supervisor/ymd.c         原生 ARM 监督：USB 阶段、ADB、T 键、fb 快照、看门狗
supervisor/run_before.sh 原版 robotd 钩子入口（运行时放到 /mnt/app）
device/ctl.sh            设备端 status/toggle/stop 控制
device/run-demo.sh       已退役的旧启动脚本（保留安全提示）
host/deploy.ps1          Windows：显式 adb 部署并启用 ymd 自启
host/restore-stock.ps1   Windows：立即停用自启、停止 ymd、恢复原厂
host/toggle.ps1          远程 SIGUSR1 维护切换（绕过物理五连按手势）
lvgl/ lv_drivers/ ...    原项目自带的 LVGL 8.2 与应用源码
lib/                     本地交叉编译用运行库
res/                     字体、图片资源
build.sh                 在 Ubuntu 构建 demo 与 ymd
pack-for-host.sh         生成共享目录发布包（含 runtime/host/docs）
probes/                  帧缓冲、转动、翻页、触摸范围探针源码
```

## 构建

在 Ubuntu（T10 开发环境）内，默认使用 `$HOME/toolchain-sunxi-musl/toolchain` 下的 OpenWrt/Linaro GCC 6.4.1（ARMv7 hard-float + musl）。工具链在别处时可在该次 shell 设置 `T10_TOOLCHAIN`：

```bash
chmod +x build.sh pack-for-host.sh device/run-demo.sh
./build.sh                # 生成 demo 与 ymd
./pack-for-host.sh        # 默认输出 /usr/win_share/lvgl-port-release
```

- **不要用 GCC 9.3 的 Buildroot 工具链替代**：实测会因 `__stat_time64` 符号在目标旧 musl 上无法启动。
- `demo` 为 ARM EABI5 hard-float、解释器 `/lib/ld-musl-armhf.so.1`；`ymd` 是独立的约 20 KB 原生 Linux ARM 程序，不依赖 LVGL。
- 编译产物不放入 Git；发布包包含按实际 SONAME 命名的运行库、字体/图片、`runtime/`、`host/` 和 `docs/AUTOSTART_T10.md`。

## 部署、切换与回滚

Windows 实体机保留自己的 adb，脚本使用显式绝对路径，不改 PATH（默认值针对作者的机器，在别处用参数传入）：

```powershell
# 安装/更新并启用开机自启；不自动重启
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1 `
  -Adb 'D:\path\to\adb.exe' -ReleaseDir 'D:\path\to\lvgl-port-release'

# 只更新程序、不启用开机接管
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1 `
  -Adb 'D:\path\to\adb.exe' -ReleaseDir 'D:\path\to\lvgl-port-release' -NoAutostart

# 立即停用自启并恢复原厂（默认不重启；加 -Reboot 可重启并恢复原厂 UVC）
powershell -ExecutionPolicy Bypass -File .\host\restore-stock.ps1 -Adb 'D:\path\to\adb.exe'

# 远程维护 SIGUSR1 toggle（故意绕过物理五连按；正常用物理 T）
powershell -ExecutionPolicy Bypass -File .\host\toggle.ps1 -Adb 'D:\path\to\adb.exe'
```

- `deploy.ps1` 只在线选择唯一设备，可 `-Serial` 指定；把 `run_before.sh` 写到 `/mnt/app/run_before.sh` 并创建 `/mnt/app/lvgl-port/autostart.enabled`。新钩子下次重启生效。
- 设备侧：`sh /mnt/app/lvgl-port/ctl.sh status|toggle|stop`。`toggle` 发 SIGUSR1，`stop` 恢复原厂并退出 ymd，但保留使能文件；持久禁用请用回滚脚本或自己移走 `run_before.sh`/删除使能标记。
- 正常运行请用物理 T：原厂界面3秒内5下进 Launcher，Launcher内1下回原厂。`toggle.ps1`/`ctl.sh toggle` 发 SIGUSR1，故意绕过五连按手势，仅用于 ADB 维护/调试。
- 自启运行时 USB gadget 保持 **ADB-only**，原厂 UVC 摄像头 gadget 暂不可用。原厂内部 UI 仍可使用；停用钩子并正常重启会恢复原厂 UVC 启动方式。

## 验证摘要与边界

最终 `ymd 1.6` 已实机验证：有线时第5下立即进入、1下回；拔线4下不进、5下进、1下回；**不插线彻底重启冷启动**后同一手势准确工作，插回线自动恢复 ADB；用户确认通过。日志还量化了旧300ms去抖导致9下才进的问题并验证80ms修正。此前已验证 Launcher 前台超128秒 ADB 在线、原厂触摸正常、SIGTERM/SIGKILL demo/SIGKILL ymd 看门狗恢复、`deploy.ps1`/`restore-stock.ps1` 工具链。详见 [docs/AUTOSTART_T10.md](docs/AUTOSTART_T10.md)。

较早移植阶段已验证：GCC 6.4.1 重建、960×240 显示、物理触摸滑动/点击进入子页面、Flappy Bird 可玩到 Game Over、双缓冲无撕裂。

当前未完全移植或未充分验证的部分：

- **音频/音视频播放**：FFmpeg/ALSA 运行库已随包且 `lv_ffmpeg_init` 正常，但 Q3 的 `/dev/spk_crtl` 功放在 T10 上不存在，真实声音输出未完成验证。
- **FTP**：目标机没有原项目假设的 `/mnt/UDISK/ftp/vsftpd` 与配置；页面明确显示不可用，未启用网络服务。
- **原厂 USB UVC 功能**：ymd 为保持 ADB 会把 gadget 改为 ADB-only；停用自启并重启恢复。原厂 `run_before.sh` 调用点依赖当前固件脚本；OTA 若改路径/实现需重测更新。
- **T 键独占**：ymd 活跃时独占 event2，原厂不能同时收到该设备上的其他按键；停用 ymd 或重启恢复。

## 致谢与许可

已核对 `albert585/box` main@7a2c8b2：它是 LVGL9 通用 V833 示例，硬编码640×480、旧 event2 键码，第一方源码没有 USB/ADB/UDC 处理（另有 v853/wayland-debug 分支，无 T10 专用实现）。可作为移植参考，但不用于修复本机连接依赖，未合入本工程。

本工程基于全志 V833 Q3 的 LVGL 社区项目分支移植，使用 LVGL 8.2、lv_lib_100ask、FFmpeg、FreeType、ALSA、cJSON、FontAwesome/字体资源等开源组件；各组件的许可文件保留在各自目录。仓库根目录的 [LICENSE](LICENSE) 沿用上游工程的 GPL-3.0。
