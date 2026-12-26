# ymlauncher — V833 阿尔法蛋 T10 的 LVGL 移植工程

面向全志 V833 / sun8iw21、Tina Linux 4.9 的阿尔法蛋 T10 词典笔。工程从一个面向同方案 Q3（240×240 方屏）的 LVGL 8.2 项目移植而来，现已适配 T10 的 960×240 横向可视区域和 `hyn_ts` 触摸屏，并在真机上运行验证。

![T10 实机主界面（由 framebuffer 还原）](docs/images/launcher-960x240.png)

> 说明：源码实际版本是 **LVGL 8.2**，没有升级到 LVGL 9。

## 当前状态

- **显示**：T10 的 framebuffer 是 480×960、32 bpp，虚拟高度 1920 表示两块硬件缓冲；实际面板只显示原始缓冲中间 240 列。驱动用软件旋转把 LVGL 的 960×240 正向画面映射到可见区，保持硬件 `rotate=0`，不依赖 G2D。
- **防撕裂**：采用双 framebuffer 整帧翻页。LVGL 只绘制到离屏 back，一帧最后一次 flush 才 `FBIOPAN_DISPLAY` 切到 back，下一帧交换前后台。慢滑、快滑均已实机复测，无撕裂。
- **触摸**：`/dev/input/event0`（`hyn_ts`），单指 MT-B。实测映射为 `逻辑X=raw_y，逻辑Y=raw_x`；原 Q3 的 `240-val` 魔数解码不再使用。
- **主界面**：针对 960×240 重排为两行三列磁贴，状态栏显示时间、电量、电压。
- **子页面**：File Manager、Calculator、Demo、Flappy Bird 可进入并渲染；FTP 页面保留了入口，但目标机缺少 `vsftpd` 后端时会明确提示并禁用按钮。
- **可恢复**：运行时只写入 `/mnt/app/lvgl-port/` 与自己的进程；不改 rootfs、分区、bootloader、env 或原厂文件。重启即可回到原厂界面，已实测 ADB 与原厂 `robotd/robot_run` 会恢复。

详细硬件实测、坐标映射公式、翻页时序和已知边界见 [docs/PORTING_T10.md](docs/PORTING_T10.md)。

## 目录

```text
platform/t10_fb.c        T10 显示：软件旋转 + 双缓冲整帧翻页
platform/t10_input.c     T10 hyn_ts 触摸读取与坐标换算
pages/page_main.c        960×240 横屏主界面
main.c                   启动、LVGL 初始化、页面入口、调试参数
lvgl/ lv_drivers/ ...    原项目自带的 LVGL 8.2 与应用源码
lib/                     交叉编译好的运行库（按 SONAME 打包）
res/                     字体、图片资源
build.sh                 在 Ubuntu 构建
pack-for-host.sh         生成共享目录发布包（库按 SONAME 改名）
device/run-demo.sh       设备端脱离 adb 启动并写日志
host/deploy.ps1          Windows：显式 adb 推送并启动
host/restore-stock.ps1   Windows：adb reboot 回原厂界面
probes/                  帧缓冲、转动、翻页、触摸范围探针源码
```

## 构建

在 Ubuntu 20.04 虚拟机（T10 开发环境）内：

```bash
chmod +x build.sh pack-for-host.sh device/run-demo.sh
./build.sh
```

- 默认优先使用 `$HOME/toolchain-sunxi-musl/toolchain` 下的 OpenWrt/Linaro GCC 6.4.1（ARMv7 hard-float + musl）。工具链在别处时可在那次 shell 里设置 `T10_TOOLCHAIN`，或直接修改 `build.sh` 默认值；不需要改系统环境变量。
- **不要用 GCC 9.3 的 Buildroot 工具链替代**：实测编出的程序会因 `__stat_time64` 符号在目标旧 musl 上无法启动。
- 编译生成 `./demo`（ARM 32-bit EABI5 hard-float，解释器 `/lib/ld-musl-armhf.so.1`）。

## 交接与 Windows ADB 部署

编译产物不放进 Git。`pack-for-host.sh` 把可执行文件、字体/图片、按实际 SONAME 命名的运行库和启动脚本复制到共享目录：

```bash
./pack-for-host.sh                 # 默认输出 /usr/win_share/lvgl-port-release
```

Windows 实体机保留自己的 adb，不必把 USB 透传给虚拟机。`deploy.ps1` 用传入的 adb 绝对路径，不修改 PATH：

```powershell
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1 `
  -Adb 'D:\path\to\adb.exe' `
  -ReleaseDir 'D:\path\to\shared\lvgl-port-release'

# 仅做页面回归时
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1 `
  -Adb 'D:\path\to\adb.exe' -ReleaseDir 'D:\path\to\shared\lvgl-port-release' `
  -Page calculator
```

支持入口：`main`、`demo`、`calculator`、`files`、`bird`、`ftp`。设备端程序以 `-d` 前台日志模式由 `setsid` 脱离 adb 启动，日志在 `/mnt/app/lvgl-port/log/run.log`。设备内运行命令可简写为：

```sh
sh /mnt/app/lvgl-port/run-demo.sh
```

恢复原厂界面：

```powershell
powershell -ExecutionPolicy Bypass -File .\host\restore-stock.ps1 -Adb 'D:\path\to\adb.exe'
```

## 验证摘要与边界

已在实机验证：GCC 6.4.1 重建；960×240 正向显示；物理触摸滑动/点击并进入子页面；Flappy Bird 可实际游玩到 Game Over；双缓冲前后台交替且无撕裂；重启返回原厂 UI、ADB 恢复后可重新部署。

当前未完全移植或未充分验证的部分：

- **音频/音视频播放**：FFmpeg/ALSA 运行库已随包且 `lv_ffmpeg_init` 正常，但原 Q3 的 `/dev/spk_crtl` 功放控制节点在 T10 上不存在，扬声器开关与声音输出未完成验证。
- **FTP**：目标机没有原项目假设的 `/mnt/UDISK/ftp/vsftpd` 与配置；页面显示不可用。未把启用网络服务作为本次移植一部分。
- **电源/Home 键与休眠**：仍沿用原 Q3 代码路径，未做完整按键矩阵与长期休眠测试。
- **未实现开机自启**：避免再次修改只读 `rootfs`/`rcS`。

## 致谢与许可

本工程基于全志 V833 Q3 的 LVGL 社区项目分支移植，使用了 LVGL 8.2、lv_lib_100ask、FFmpeg、FreeType、ALSA、cJSON、FontAwesome/字体资源等开源组件；各组件的许可文件保留在各自目录。仓库根目录的 [LICENSE](LICENSE) 沿用上游工程的 GPL-3.0。
