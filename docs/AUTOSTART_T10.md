# T10 原版 rootfs 下的开机自启、ADB 与 T 键切换

本文记录最终实机版本 `ymd 1.4`（按用户最终要求：**开机先进入并保持原厂程序，第一次按 T 才进入 Launcher**）。目标机为阿尔法蛋 T10（V833 / sun8iw21，
Tina Linux 4.9，armv7 hard-float musl），**rootfs 不写入、不重打包、不替换厂商库或
`robot_run`**。

## 1. 为什么能不改 rootfs

当前设备原版只读 squashfs 里的 `/etc/init.d/robotd`（MD5
`16044facacdbace246d9cf90f73b0785`）本来就包含：

```sh
chmod 777 /mnt/app/run_before.sh
chmod 777 /mnt/app/run_after.sh
...
while true; do
    /mnt/app/run_before.sh
    ...
    /mnt/app/firmware/robot_run
    ...
    /mnt/app/run_after.sh
    ...
done
```

它是原厂脚本已有的调用，不是作者改版 rootfs 的 `startup.sh`。原厂出厂时只缺
`/mnt/app/run_before.sh` 这个文件；在本来就有的可写 ext4 `/mnt/app` 中创建它即可。

早期对照用的一份本地 `squashfs-root` 带有 `S99start-adb` 等 2025-11-09 的二次修改，
不是当前机器的原厂镜像。判断以当前设备上的只读 rootfs 为准。

## 2. 实际部署的文件

| 路径 | 作用 |
|---|---|
| `/mnt/app/run_before.sh` | 原厂 `robotd` 调用的入口。仅检查使能标记，后台启动 `bin/ymd`，立刻返回 0；不阻塞原厂启动链。 |
| `/mnt/app/lvgl-port/autostart.enabled` | 使能标记；删除它或移走 `run_before.sh` 即可阻止下次开机启动监督程序。 |
| `/mnt/app/lvgl-port/bin/ymd` | 约 20 KB 的原生 ARM 监督程序（`ymd 1.4`）。 |
| `/mnt/app/lvgl-port/bin/demo` | LVGL 8.2 Launcher；已删除旧版 `killall robotd/robot_run`、读 event2、直接 reboot 等 Q3 行为。 |
| `/mnt/app/lvgl-port/ctl.sh` | `status` / `toggle` / `stop` 辅助脚本。 |
| `/mnt/app/lvgl-port/log/{ymd,launcher,usb-mode}.log` | 监督/启动/厂商 USB 模式切换日志。 |
| `/mnt/app/lvgl-port/run/stock_fb.bin` | 最近一次冻结原厂时的完整 framebuffer 快照（3,686,400 字节 + 头），供热看门狗崩溃恢复。 |

所有文件都在 `/mnt/app`，不在 `/etc`、`/lib`、`/mnt/app/firmware` 或 flash 分区。

## 3. 冷启动顺序（关键：先让原厂完成 USB，再切 ADB）

实测该固件冷启动时，`robot_run` 会先短暂把 USB 配成 ADB，随后在约 14.6 秒切换成
**UVC 摄像头 gadget**，同时 `adbd` 进程虽然存在，但主机已看不到 ADB。这就是为什么：

- 不能只调用 `/etc/init.d/adbd start`——早启的 ADB 会被随后绑定的 UVC 覆盖；
- 不能看到 `adbd`+`CONFIGURED` 就立即冻结 `robot_run`——会冻结在半初始化状态，原厂
  触摸/ADB 都可能异常。

最终 `ymd 1.4` 的时序：

1. `run_before.sh` 后台启动 ymd；原厂继续启动 `robot_run`、`daemond`、ADB、USB 助手。
2. ymd 独占打开并 `EVIOCGRAB` `/dev/input/event2`；只观察，不写 USB、不触碰原厂。
3. 轮询真正的 configfs function 链接。冷启动实测：
   - 内核 uptime ~13s：原厂短暂 ADB gadget；ymd 只看到不足 3s 的 ADB，不接管；
   - ~14.7s：`uvc_function_bind`，USB 变成 `uvc.usb0` + `configured`；ymd 等它稳定 2s；
   - ~17.18s：ymd 调用原厂自带的
     `/mnt/app/firmware/tools/set_usb_mode adb_on`。该脚本解绑 UVC、只保留
     `ffs.adb`，复用已存在的原厂 adbd，重新连接主机；
   - ~17.52s：内核显示 ADB gadget 重新 `CONFIGURED`；ymd 再稳定观察 6s；
   - ADB-only 稳定后：写日志 `boot default is STOCK`，**不保存快照、不 SIGSTOP、不启动 demo**。原厂 `robot_run` 继续在前台正常运行，原厂触摸正常；ymd 以 STOCK 状态常驻并继续持有 event2 等第一次 T。
4. 第一次 T（或 SIGUSR1）：才执行下面的 STOCK→LAUNCHER 状态机。`demo` 进入 managed 模式后打开 `event1` 并 grab，touch `event0` 也 grab；自动 `mem` 深睡被禁用，屏幕熄灭只走电源键的 LCD close，不挂 CPU/USB。再按 T 恢复原厂后这些 fd/grab 全部释放。
5. 用 `set_usb_mode adb_on` 而不是 `adbd` init 脚本，保留原厂 USB gadget 的
   `20220923` 序列号和正常主机识别。

实机证据（`ymd.log` + `dmesg`）：

```
gadget mode: not-configured -> ADB ...            (短暂，不接管)
gadget mode: ADB -> not-configured -> UVC ...
stock UVC phase is complete; safe to select ADB mode
selecting vendor ADB-only USB mode via /mnt/app/firmware/tools/set_usb_mode adb_on
vendor USB helper returned 0
ADB-only gadget configured, adbd pid=1412; holding 6s for host enumeration
ADB-only gadget stable for 6s; host ADB should now be usable
boot default is STOCK; original UI stays foreground, press T for Launcher
ADB daemon is running: pid=1410
```

主机 `adb devices -l` 冷启动后自动出现 `20220923 device`，无需再手点隐藏设置。

## 4. T 键切换状态机

`/dev/input/event2`（`sunxi-gpadc0`）只由 ymd 打开并 grab。实测 T 按下上报
`EV_KEY code=217 value=1`，抬起 `value=0`。实现上对 event2 的任何 `EV_KEY value==1`
触发一次切换，`value==2` 自动重复忽略，300ms 去抖。

- **STOCK → LAUNCHER**：确认 ADB-only gadget 且 adbd 存活；SIGSTOP `robot_run`，读整个
  `/dev/fb0`（两块 480×960 页面，记录当前 yoffset）并保存；fork/exec
  `/mnt/app/lvgl-port/bin/demo -d --managed`。
- **LAUNCHER → STOCK**：SIGTERM demo（其信号处理置退出标志、munmap/关 fd、释放 grab）；
  ymd 等子进程退出最多 2s，必要时 SIGKILL；把完整 framebuffer 快照写回、恢复原
  yoffset，再 SIGCONT `robot_run`。不重启设备，不杀 robotd。
- **Launcher 内点击 `Stock Firmware`**：只置退出标志正常退出；ymd 的 `waitpid` 发现后
  恢复原厂，作用同 T 回原厂。
- **SIGUSR1** 给 ymd：与 T 键等价，是 ADB 调试/远程恢复入口；`ctl.sh toggle` 发送。
- **SIGTERM** 给 ymd：若在 Launcher 先恢复原厂，再解除看门狗、释放 event2、写
  state=stopped 后正常退出。`ctl.sh stop` 走此路径。

v1.3 阶段已由用户实测真实 T 键往返及原厂触摸正常。改成 v1.4 的默认 stock 只改了启动末尾是否主动调用 `enter_launcher()`；最终冷启动后用 `ctl.sh toggle`（和 T 相同的 SIGUSR1 状态机）验证了 stock→launcher→stock，日志记录了 `launcher started` 与 `resumed`；最终停在 stock，`demo` 不存在，原厂 `robot_run` 为 S。

## 5. 故障安全

1. ymd 的看门狗是独立子进程，通过 pipe 感知主进程死亡。主进程被 SIGKILL/异常退出时
   pipe EOF，看门狗读取已落盘的 `stock_fb.bin`，杀掉仍存活的 demo（若 PID/exe 匹配），
   写回原厂双 framebuffer，`SIGCONT robot_run`，把 state 改回 stock。
2. Launcher 自身崩溃/被 SIGKILL：父 ymd `waitpid` 发现非正常退出，同样恢复原厂画面和
   进程并停在 stock；不会无限拉起崩溃 UI。
3. 开机若 45s 内等不到稳定的原厂 USB 阶段：只记录超时并保持原厂可见，不冻结。
4. ADB 掉线监控：ymd 常驻期间每秒看 adbd/gadget；缺失超过宽限则再调用厂商
   `set_usb_mode adb_on` 恢复，不触发重启。
5. 已做破坏性恢复测试：正常退出 demo、SIGKILL demo、SIGKILL ymd 父进程，三者最终
   `robot_run` 均回到 S 运行态，framebuffer 与冻结前 SHA256 完全一致；T 键真实用户
   测试也通过。

## 6. 安装、状态、停用与回滚

完整发布包解压后，Windows 侧（默认 ADB 路径见脚本参数）：

```powershell
# 安装/更新并启用开机监督入口（下次重启生效，先原厂，T 可进 Launcher；不刷写 rootfs）
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1

# 仅更新程序，不启用开机钩子
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1 -NoAutostart

# 立即回原厂并停用后续自启（不删除程序/日志）
powershell -ExecutionPolicy Bypass -File .\host\restore-stock.ps1

# 仅做 SIGUSR1 维护切换（正常用物理 T）
powershell -ExecutionPolicy Bypass -File .\host\toggle.ps1
```

脚本不固定 ADB 序列号：可自动选唯一在线设备，若同时有多台用 `-Serial` 指定。

设备侧：

```sh
sh /mnt/app/lvgl-port/ctl.sh status   # state / ymd / demo / adbd / robot stat
sh /mnt/app/lvgl-port/ctl.sh toggle   # SIGUSR1，同 T 键状态机
sh /mnt/app/lvgl-port/ctl.sh stop     # 恢复原厂并退出 ymd；不删除自启钩子
```

彻底回到出厂启动行为：`restore-stock.ps1` 把 `/mnt/app/run_before.sh` 移到
`/mnt/app/lvgl-port/run_before.sh.disabled`，删 `autostart.enabled`，停止 ymd。
需要完整回到原厂 USB UVC 模式时再正常重启一次（停用钩子后的原厂启动会自行绑定 UVC）。

## 7. 已知取舍

- ADB-only 模式要占用 configfs UVC function：使用 Launcher/ymd 时原厂 USB 摄像头
  gadget 不可用；原厂内部界面仍可用，停用自启并重启可完全恢复原厂 USB 模式。
- 为独占 T 键，ymd 在运行期间 grab event2；回到原厂后原厂其他 event2 功能键也不会
  收到事件，直到停用 ymd 或重启。电源键 event1 在 managed demo 内 grab，退出即释放。
- `ymd` 依赖设备已有的 `/mnt/app/firmware/tools/set_usb_mode`，该脚本随原厂
  firmware 分区提供；如果 OTA 改了路径/实现，需要在 `ymd.c` 更新并重测。
- 这依赖 `/mnt/app/run_before.sh` 这一**原版 robotd 调用点**，不是作者改版 rootfs 的
  `/mnt/UDISK/startup.sh`，也不适用于把原厂 rootfs 换成社区改版后的环境。
