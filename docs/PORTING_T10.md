# T10 移植笔记：从 Q3 的 240×240 到 960×240，以及撕裂修复

本文记录本仓库当前实现所依据的实机观测。目标是一台全志 V833 阿尔法蛋 T10 词典笔，源码基线是面向同芯片 Q3 方屏的 LVGL 8.2 项目（`lvgl_v833_q3-main` 分支）。项目目录名可能带 `lvgl9`，但源码版本应以 `lvgl/lvgl.h` 为准：`LVGL_VERSION_MAJOR 8`、`LVGL_VERSION_MINOR 2`。

## 1. 目标机实机数据

| 项目 | 实测结果 |
|---|---|
| 内核 / 平台 | `Linux Tina 4.9.191 #21 PREEMPT armv7l`，`sun8iw21`，Cortex-A7 rev5，ARMv7 hard-float + NEON |
| 内存 | `MemTotal: 503692 kB`（约 512 MB） |
| 根文件系统 | squashfs 只读，启动自 `rootfs1`（mmcblk0p6） |
| 应用数据区 | `/mnt/app` ext4 可写，约 27 GB，其中可用约 15 GB |
| framebuffer 变量 | `xres=480 yres=960 xres_virtual=480 yres_virtual=1920 bpp=32` |
| framebuffer 固定信息 | `line_length=1920`、`smem_len=3686400`、不可变内存映射 |
| 像素格式 | 字段偏移 R=16、G=8、B=0、A=24；内存字节 B,G,R,A，uint32 为 `0xAARRGGBB`，与 LVGL 32 位色一致 |
| 硬件缓冲 | 两块 480×960，起始行 `yoffset=0` 和 `yoffset=960`；`FBIOPAN_DISPLAY` 可切换当前扫描页 |
| 实际可见区 | 原始缓冲只有中间 x=120..359（240 列）可见；转为正向是 960×240 横屏 |
| 触摸 | `/dev/input/event0`，`hyn_ts`，单指 MT-B；`BTN_TOUCH=0x14a`，`ABS_MT_POSITION_X=0x35`，`ABS_MT_POSITION_Y=0x36` |
| 其它输入 | event1 `axp2101-pek`、event2 `sunxi-gpadc0`、event3 `sunxi-gpadc1`、event4 `gpio-keys` |
| 显卡硬件加速 | V833 无可用 G2D；使用 CPU/SW 绘制 |

### `virtual_size=480,1920` 不是显示分辨率

`/sys/class/graphics/fb0/virtual_size` 给出 480×1920，但 `modes` 为 `U:480x960p-61`，`FBIOGET_VSCREENINFO` 得到 `xres=480 yres=960 yres_virtual=1920`。多出来的 960 行是第二个 framebuffer。把 `virtual_size` 当分辨率会把画面写到不可见处。

把原始 480×960 帧顺时针转 90°，得到 960×480 的预览；其中像素只在纵向第 120..359 行有内容。对应回原始内存就是只显示 x=120..359。原厂 UI 也是这样排布。于是 LVGL 逻辑显示设为正向 **960×240**。

## 2. 软件旋转映射

对 LVGL 逻辑坐标 `(lx, ly)`，`0<=lx<960, 0<=ly<240`，写入一块原始缓冲：

```
raw_x = 120 + ly
raw_y = 959 - lx
word_index = draw_yoffset_rows * (line_length / 4) + raw_y * (line_length / 4) + raw_x
```

- `draw_yoffset_rows` 是该帧所画硬件缓冲的 yoffset（0 或 960）。
- 像素为 LVGL `lv_color_t.full | 0xFF000000`（强制 alpha 不透明）。
- 仅写可见的中间 240 列，不碰两侧丢弃区域。
- 保持 `fb.rotate=0`。不要照搬 Q3 的 `vinfo->rotate=3; FBIOPUT_VSCREENINFO`：在当前机型上写该值虽返回成功，但几何尺寸保持不变，且不必要。

## 3. 触摸映射

原 Q3 的 `lv_drivers/indev/evdev.c` 直接读 16 字节事件并用魔数组合 type/code，把 X 写成 `240 - val`。这仅适合 Q3 的 240×240。

在 T10 上采集实际触摸（长距离滑动及四角点按）后得到：

- `ABS_MT_POSITION_Y` 范围约 0..960，递增方向 = 屏幕从左到右的逻辑 X。
- `ABS_MT_POSITION_X` 范围约 0..240，递增方向 = 屏幕从上到下的逻辑 Y。
- `BTN_TOUCH` 的 value 1 为按下、0 抬起；单指，按下前会先出现 `ABS_MT_TRACKING_ID=value`。
- 不镜像、不缩放，控制器上报的 X 已落在可见 240 行范围内。ioctl 报告的 `ABS_MT_POSITION_X max=480` 比实际坐标范围大，不能直接拿来做比例缩放。

```c
lx = raw_y;   // clamp 0..959
ly = raw_x;   // clamp 0..239
```

实现见 [platform/t10_input.c](../platform/t10_input.c)：按标准 `struct input_event` 读取，处理 `EV_ABS` 与 `EV_KEY/BTN_TOUCH`，保留最近一次坐标，抬起时只改状态。每次触摸会打印日志便于校准：

```
[t10-input] tap #16 raw=(109,709) logical=(709,109)
```

## 4. 撕裂原因与双 framebuffer 翻页

### 第一版为什么撕裂

第一版为尽快点亮，`fbdev_flush` 把每个脏矩形直接写入当前正在被 LCD 扫描的那块原始缓冲，而且每约 30 ms 更新一次。列表滑动/触摸重绘时，屏幕扫描位置和 CPU 写入位置同时移动：扫描器可能在一帧里读到上半部分旧内容、下半部分新内容，表现为横向撕裂线或半旧半新。

### 最终实现

T10 本来就有两块硬件帧缓冲，所以无需额外分配大显存：

1. 初始化时记录 `front_yoffset=vinfo.yoffset`（开发时通常是 960），另一块 `back_yoffset = front==0 ? 960 : 0`。
2. LVGL 只往 back 画。LVGL 的普通刷新只重画脏区，因此一帧开始时先把当前 front 的可见中列复制到 back，补全底图；`memcpy` 960 行 × 240 像素 × 4 字节 = 921600 字节。
3. 本帧的所有 `flush_cb` 调用将各自脏矩形经软件旋转写入 back。
4. 只有 `lv_disp_flush_is_last(drv)==true`（`lv_disp_flush_ready` 之前判断）时才 `__sync_synchronize()`，然后 `ioctl(fbfd, FBIOPAN_DISPLAY, &pan)`，`pan.yoffset=back_yoffset`。成功后交换 front/back，再调用 `lv_disp_flush_ready`。
5. 翻页后调用 `FBIO_WAITFORVSYNC`（目标返回成功；若驱动不支持则忽略）。
6. 若某内核 `FBIOPAN_DISPLAY` 失败：把已画完的 back 拷贝到 front、改为后续直接画 front，保证可用性而不是黑屏。

时序示意：

```
frame N:   copy front -> back; dirty rects -> back; FBIOPAN_DISPLAY(back); swap
frame N+1: copy new front(=>back) -> other back; dirty rects; flip; swap
```

实际运行日志（开启 `-d`）：

```
[t10-fb] page-flip double buffering enabled; one off-screen draw then FBIOPAN_DISPLAY per frame
[t10-fb] frame #1: flushes=1 dirty_px=230400, presented yoffset=0, next back=960
[t10-fb] frame #2: flushes=1 dirty_px=4290, presented yoffset=960, next back=0
[t10-fb] frame #3: flushes=1 dirty_px=4290, presented yoffset=0, next back=960
[t10-fb] frame #4: flushes=1 dirty_px=4290, presented yoffset=960, next back=0
...
[t10-fb] frame #3900: flushes=2 dirty_px=15564, presented yoffset=960, next back=0
```

`frame #3900` 一帧内有两个脏区 flush，但只做了一次整帧翻页。实测慢滑、快滑后用户确认撕裂消失。测试时还在 Flappy Bird 页面实际游玩到 Game Over 并返回继续操作，没有坏帧/崩溃。

### 性能与内存

- 两块 LVGL 绘制缓冲各 960×240×4 = 921600 字节，共约 1.84 MB（静态分配）；LVGL 内存池 `LV_MEM_SIZE=5 MB`；目标约 512 MB RAM，运行时 MemAvailable 约 470 MB。
- 每帧固定额外复制约 0.92 MB 可见区；只画脏区、整帧只翻页一次。实测交互流畅且无撕裂。`LV_USE_PERF_MONITOR` 最终关闭，避免性能数字遮挡状态栏。
- 关闭 G2D 依赖，LVGL 软件绘制。若未来能拿到厂商 G2D，仅在确认有开放 API 后再考虑加速。

## 5. 构建工具链坑

目标用户态是 32 位 ARM hard-float、musl。验证可用的工具链是 OpenWrt/Linaro GCC 6.4.1：

```
arm-openwrt-linux-muslgnueabi-gcc (GCC) 6.4.1 20171111
```

`build.sh` 默认从 `$HOME/toolchain-sunxi-musl/toolchain` 查找，并导出 `STAGING_DIR`、`CC` 等只在本脚本子进程有效的变量。另一套常见工具链 `$HOME/armv7-eabihf--musl--stable`（Buildroot GCC 9.3.0）也能完成编译，但生成的动态程序在目标上报：

```
Error relocating ...: __stat_time64: symbol not found
```

因此本项目不采用它。链接项目 `lib/` 时 ld 会对部分预编译 `.so` 输出 `.dynsym local symbol ...` 提示，但可成功链接运行；这不是致命错误。

### SONAME 与共享库

可执行文件 NEEDED 的是版本化名字（例如 `libavcodec.so.58`、`libavformat.so.58`、`libfreetype.so.6`、`libasound.so.2`），而库里不少文件最初以 `libavcodec.so` 这类不带版本名存放。`pack-for-host.sh` 用 `readelf -d` 取每个 `.so` 的真实 SONAME 复制为同名文件。运行时：

```sh
cd /mnt/app/lvgl-port
LD_LIBRARY_PATH=/mnt/app/lvgl-port/lib ./bin/demo -d
```

`run-demo.sh` 封装了这些步骤。不要只复制不带版本的 `.so` 名，否则 musl loader 会找不到 NEEDED 文件。

## 6. 运行、调试、恢复

- 设备端目录 `/mnt/app/lvgl-port/{bin,lib,res,log}`。启动程序在内存里 `killall robotd robot_run robot_run_1` 后接管 `/dev/fb0`，不修改这些文件或任何系统分区。
- `run-demo.sh [--page=...]`：清日志、`setsid` 启动 `demo -d`、写 `run.pid`，等待 1 秒确认进程存活。`setsid` 脱离 adb，关闭主机 adb 连接后程序继续运行。
- 调试参数：`-d` 前台日志；`--page=main|demo|calculator|files|bird|ftp` 直接进入指定页面用于回归；`-w` 是上游保留的看门狗模式，本次未作为主要路径验证。
- 返回原厂：直接 `adb reboot`，或 Windows 的 `host/restore-stock.ps1`。已实测重启后原厂工厂模式界面、`robotd`、`robot_run`、`adbd` 恢复。Windows 的 adb server 在重启后偶尔显示无设备，`adb kill-server` 再 `adb devices` 可恢复（`deploy.ps1` 会自动重试一次）。
- 不同机器上的 adb 版本可见性可能不同。开发机上更新的 adb 37.0.0 枚举不到该设备，而 adb 31.0.3 可以；脚本因此要求显式传一个能识别设备的 `-Adb <绝对路径>`。
- 不实现开机自启，不把 `robotd` 或 `robot_run` 替换；避免重复先前修改只读 `rootfs/rcS` 导致的风险。

## 7. 验证边界（重要）

已验证可用：显示方向/满宽、触摸坐标、页面导航、Flappy Bird 可玩、双缓冲无撕裂、回原厂并再次部署。

仍未完成/未验证：

- **音频/视频输出**：原 Q3 用 `/dev/spk_crtl` 开关功放，T10 的目标 `/dev` 无此节点。库能加载且 FFmpeg 能读 PNG（Demo 页头像可显示），但声音没有验证，不应声称播放器已完整移植。要做需改 `platform/audio_ctrl.c`，接目标 ALSA 路由并找正确的功放 GPIO/开关。
- **FTP 服务**：目标没有原项目假设的 `/mnt/UDISK/ftp/vsftpd` 与配置；`page_ftp.c` 会明确显示不可用并禁用按钮。未选择往设备装/启动额外网络服务。
- **按键与休眠**：event1 电源键路径沿用上游 Q3 的 ioctl 与 `/proc/sprocomm_tpInfo` 控制；调试日志中曾触发 `power_down/power_up -> tp/lcd closed -> reopened` 后继续渲染，但未做完整电源管理/Home 键长期测试。
- **子页面布局**：主界面专门重排为横屏；Calculator/Demo/Bird 等沿用百分比自适应并截图确认能显示，未做每个按钮的自动化回归。Bird 的贴图仍来自原方屏素材，在 960×240 上拉伸显示。
- **未做固件级启动/签名/刷写**，所有验证仅用户态可写区。

## 8. 复现探针

`probes/` 保留不依赖 LVGL 的小工具源码，可在新机型/新固件先做只读探测：

- `fbprobe.c`：打印 FBIOGET_VSCREENINFO/FSCREENINFO 全部字段、sysfs 值、mmap 可读性。
- `touchprobe.c`：打印 evdev ABS 范围；给秒数参数可监听原始 type/code/value 事件。例如 `touchprobe 30`。
- `rotateprobe.c`：尝试 `FBIOPUT_VSCREENINFO(rotate=0..3)` 并打印返回和前后 var；仅调试，不要作为最终运行依赖。
- `panprobe.c`：读 var、尝试 `FBIOPAN_DISPLAY yoffset`、查询 `FBIO_WAITFORVSYNC`。用于确认双缓冲偏移。

在目标同代 GCC 6.4.1 下可直接动态编译；它们需 libc，不能替代正式 `build.sh` 的完整工程构建。
