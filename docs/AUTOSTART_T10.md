# T10 原版 rootfs 下的开机自启、ADB 与 5 次 T 键进入 Launcher

本文记录最终实机版本 **`ymd 1.6`**。目标机为阿尔法蛋 T10（V833 / sun8iw21，Tina Linux 4.9，armv7 hard-float musl）。**rootfs 不写入、不重打包、不替换厂商库或 `robot_run`。**

最终交互规则：

- 开机先进入并保持**原厂程序**，不自动显示 Launcher。
- 在原厂界面，**3 秒内连续按 5 下 T** 才进入 LVGL Launcher。
- 在 Launcher 中，**按 1 下 T**（或点 `Stock Firmware`）立即回原厂。
- 以上本地切换**完全不依赖 USB 线或 ADB**；不插电脑、冷启动、电池供电均可使用。
- 只有 USB 线连接到电脑时，后台才执行 ADB 自动可用逻辑；拔线不影响本地切换。

## 1. 为什么能不改 rootfs

当前设备原版只读 squashfs 里的 `/etc/init.d/robotd`（MD5 `16044facacdbace246d9cf90f73b0785`）本来就包含：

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
done
```

它是原厂脚本已有的调用，不是作者改版 rootfs 的 `/mnt/UDISK/startup.sh`。原厂出厂时只缺 `/mnt/app/run_before.sh` 这个文件；在本来就有的可写 ext4 `/mnt/app` 中创建它即可。

早期对照用的一份本地 `squashfs-root` 带有 `S99start-adb` 等二次修改，不是当前机器的原厂镜像。判断以当前设备上的只读 rootfs 为准。

## 2. 实际部署的文件

| 路径 | 作用 |
|---|---|
| `/mnt/app/run_before.sh` | 原厂 `robotd` 调用的入口。仅检查使能标记，后台启动 `bin/ymd`，立刻返回 0；不阻塞原厂启动链。 |
| `/mnt/app/lvgl-port/autostart.enabled` | 使能标记；删除它或移走 `run_before.sh` 即可阻止下次开机启动监督程序。 |
| `/mnt/app/lvgl-port/bin/ymd` | 约 19.5 KB 的原生 ARM 监督程序（`ymd 1.6`，SHA256 `de1f5375cf14817c52784ad56be419ce96d33708e7917151c9dcb38a64eb2d67`）。 |
| `/mnt/app/lvgl-port/bin/demo` | LVGL 8.2 Launcher；已删除旧版 `killall robotd/robot_run`、读 event2、直接 reboot 等 Q3 行为。 |
| `/mnt/app/lvgl-port/ctl.sh` | `status` / `toggle` / `stop` 辅助脚本。`toggle` 是远程维护入口，不属于物理 T 手势。 |
| `/mnt/app/lvgl-port/log/{ymd,launcher,usb-mode}.log` | 监督、启动、厂商 USB 模式切换日志。 |
| `/mnt/app/lvgl-port/run/stock_fb.bin` | 最近一次冻结原厂时的完整 framebuffer 快照（3,686,400 字节 + 头），供热看门狗崩溃恢复。 |

所有文件都在 `/mnt/app`，不在 `/etc`、`/lib`、`/mnt/app/firmware` 或 flash 分区。

## 3. 冷启动：USB/ADB 完全异步，不参与本地切换门控

### 3.1 已修复的“必须连电脑才能进 Launcher”根因

v1.4 有两个错误的强耦合：

1. 主循环在 `wait_for_stock_ready()` 中先等原厂 UVC/ADB gadget `CONFIGURED`，没有电脑时它会等 45 秒，按键不被处理；
2. `enter_launcher()` / `prepare_adb_for_launcher()` 要求 `adbd` 在且 gadget 为 ADB-only。

不插线时 USB 未枚举，这两处就会拒绝冻结 `robot_run`，于是表现为“只有连电脑（甚至不需要 ADB 连接建立）才切得到 LVGL”。

v1.5/1.6 已把两条链拆开：

- **本地 UI 链**：主事件循环启动后立即轮询 event2，从不等待 USB/ADB。`service_local_ready()` 只观察原厂 `robot_run` 和它拉起的 `S99usb` 助手是否连续存在 3 秒；满足即允许本地冻结/恢复。`enter_launcher()` 只检查本地初始化完成和 `robot_run` 存在，完全不检查 `adbd` 或 USB gadget。
- **USB/ADB 后台链**：`service_adb()` 非阻塞地每 ~100ms 维护；`/sys/class/power_supply/usb/online=0` 时直接返回，不运行厂商 USB 助手。背景里有电脑时按下面的原厂 UVC 顺序自动切 ADB，绝不阻塞按键或接管。

### 3.2 插着 USB 的有线冷启动（v1.6 实测）

该固件原厂 `robot_run` 冷启动会短暂配成 ADB，再在约 14–15 秒切成 **UVC 摄像头 gadget**；`adbd` 进程此时可能已经在跑，但主机看不到 ADB。最终异步时序：

1. ymd 启动后进入事件循环，原厂继续启动 `robot_run`、`daemond`、adbd、USB helper。
2. ymd 观察 gadget 从短暂的 ADB 转成 `uvc.usb0` + configured，稳定 2 秒后调用原厂 `/mnt/app/firmware/tools/set_usb_mode adb_on`。
3. 厂商助手解开 UVC、保留/启动原厂 adbd、绑定 ADB-only gadget；ymd 确认 ADB-only 稳定 3 秒并记录 `ADB ready`。
4. 无论 USB 已完成、尚在切换、完全没插线，ymd 都保持 STOCK；不会主动冻结原厂。v1.6 有线冷启动后主机自动看到 ADB，`state=stock`、`demo=none`、`robot_run=S`。

v1.6 有线冷启动实测日志片段：

```
USB cable connected; automatic ADB bring-up active (Launcher T gesture remains local)
gadget mode: not-configured -> ADB ...           (仅短暂出现，稳定窗口未完成)
gadget mode: ADB -> not-configured -> UVC ...
stock UVC gadget active; holding 2s before vendor ADB switch
stock UVC phase stable for 2s; selecting ADB-only mode
selecting vendor ADB-only USB mode via /mnt/app/firmware/tools/set_usb_mode adb_on
vendor USB helper returned 0
gadget mode: not-configured -> ADB ...
ADB-only gadget configured, adbd pid=1411; holding 3s for host enumeration
ADB ready: ADB-only gadget stable for 3s
```

### 3.3 完全不插电脑的冷启动（真实用户测试）

v1.6 日志（用户拔线、彻底重启后实测）：

```
ymd 1.6 starting pid=1278
USB cable disconnected; ADB bring-up deferred, local T gesture still enabled
stock local init: robot_run pid=1280 and USB helper pid=1370 present; holding 3s
stock local init stable for 3s; T gesture enabled (USB cable=disconnected)
T gesture: 1/5 ... 2/5 ... 3/5 ... 4/5 ...
T gesture recognized: 5 presses within 3s
entering launcher: local-only hand-over (USB cable=disconnected); ADB is independent
launcher started ...; stock robot_run ... frozen
T key in Launcher: switching back to STOCK
...
stock robot_run ... resumed
```

用户结论“解决了，已插回”。日志证明拔线冷启动后 4 下不进入，第 5 下进入 Launcher，按 1 下回原厂；再测第二次同样进入并返回。系统全程未使用任何 ADB 命令，断开状态 ADB bring-up 被推迟。

插回电脑后，后台观察到 cable connected → UVC 稳定 2s → 厂商 `adb_on` → ADB-only 稳定3s，主机自动恢复 ADB；用户无需按键或手动开 ADB。

## 4. T 键手势与去抖（v1.6 实测数据）

`/dev/input/event2`（`sunxi-gpadc0`）由 ymd 独占 grab。实测 T 下/上为 `EV_KEY code=217 value=1/0`。

- **STOCK：3 秒内 5 下**。从第一下被接受的按下开始计时，第 5 下距第一下不超过 3000ms 才触发；超时则下一次重新按第 1 下计数。只有 1、2、3、4 下不改变界面。
- **LAUNCHER：1 下**立即回原厂（库存触摸/画面恢复由 ymd 完成）。
- **SIGUSR1** 给 ymd：远程维护直接 toggle（STOCK↔LAUNCHER），不要求 5 下，用于 `ctl.sh toggle` / `toggle.ps1` 调试；物理 T 使用上述手势。
- `Stock Firmware` 磁贴只正常退出 Launcher，ymd 发现后恢复原厂；同单下 T 回原厂。

**为何最初需要按到约 9 下：** v1.5 初版把 300ms 去抖用在连按计数上。真实快速按压的下降沿间隔分布（v1.5 日志统计 153 次 `value=1`）：

- 真实点按间隔绝大多数约 **120–244ms**；按 5 下只需约 0.6–1.2 秒；
- 触点重复/回弹只有 **0–33ms** 间隔的少数重复下降沿。

300ms 去抖会把快速连按中每隔一下真实按键丢掉，所以用户按 9 下才累计到 5 个被接受下降沿。v1.6 改为：

- **STOCK 连续点按去抖 80ms**：忽略 0–33ms 接触重复，保留 120ms 以上的每次真实按压；
- 离开/进入 Launcher 的模式切换仍保留 **300ms guard**，防止退出时排队残留的弹跳被误算为新手势起点。

实测 v1.6：

1. 有线原厂界面：第 5 下立即进入 Launcher；按 1 下回原厂。
2. 拔线后：先按 4 下仍在原厂；再按 5 下，第 5 下进入 Launcher；按 1 下回原厂。
3. 不插线彻底重启后重复上述手势仍准确；用户确认通过。
4. 日志中离线冷启动首轮计数：1/5→2/5→3/5→4/5（继续等待第5下），第二次连续点按第5下触发进入并记录 `launcher started`。

## 5. 切换状态机与故障安全

- **STOCK → LAUNCHER**：本地初始化稳定、`robot_run` 存在即可；SIGSTOP `robot_run`，读取整个 `/dev/fb0`（两块 480×960 页面并记录 yoffset）保存快照，fork/exec `/mnt/app/lvgl-port/bin/demo -d --managed`。不访问/不依赖 USB。
- **LAUNCHER → STOCK**：SIGTERM demo（退出标志、munmap/关 fd、释放 grab），等待最多 2s，必要时 SIGKILL；把完整 framebuffer 快照写回、恢复原 yoffset，再 SIGCONT `robot_run`。不重启，不杀 robotd。
- 只有 Launcher 的 managed demo 会 grab event0/event1 并禁用旧 Q3 的 60 秒 `mem` 深睡；退出回原厂时全部释放。原厂默认 STOCK 时触摸由原厂独占，用户已实测正常。
- ymd 独占 event2 后，原厂无法同时收到 event2 的按键；T 专用于上述手势/退出，停用 ymd 后恢复原厂 event2。
- **看门狗**：独立子进程 pipe EOF 感知 ymd 意外死亡，读 `/mnt/app/lvgl-port/run/stock_fb.bin`，杀掉仍活着的 demo，写回原厂 framebuffer 并 SIGCONT `robot_run`；已验证 SIGTERM/SIGKILL demo、SIGKILL ymd 后恢复原厂，快照前后 framebuffer SHA256 一致。
- Launcher 自身崩溃/被 SIGKILL：父 ymd waitpid 发现后恢复原厂并停在 stock，不无限拉起崩溃 UI。
- ADB 后台 service 只操作 USB configfs，不写 display/touch，也不以成功为本地切换前提；无 cable 时不执行厂商助手，避免无意义改写。

## 6. 对 albert585/box 的核对

已拉取 `https://github.com/albert585/box` 当前 `main`，commit `7a2c8b21f31d93bf51a8c048760f29ba53e70b0e`（2026-07-17），并检查分支列表（另有 `v853`、`wayland-debug`，无 T10 专用分支）。结论：

- `src/main.c` 只有 LVGL 主循环、sleep/power 标志和 Q3 式键处理；
- `src/arch/armhf/chips/v833/display.c` 硬编码显示 640×480，触摸/电源仍用旧 `event0/event2` 与魔数键码；这套不是本机 T10 的 960×240 / 480×960 布局；
- 第一方 `src/` 下没有 USB gadget、ADB、UDC、OTG 或切 USB 模式的实现，`git grep` 的 USB/ADB 相关结果为空；
- `power.c` 的 `arch_deep_sleep()` 只设置标志并使用空 CPU powersave，未提供拔线检测或可复用的 ADB 启动逻辑。

因此它可作为 V833 的 LVGL9/电池读取参考，但不能解决“必须连电脑才能切 Launcher”。本次修复依据本机实测 sysfs/按键时序完成，没有把 box 的 640×480/旧键码代码合入。

## 7. 安装、状态、停用与回滚

完整发布包解压后，Windows 侧（默认 ADB 路径见脚本参数）：

```powershell
# 安装/更新并启用 ymd 开机监督（下次重启生效；默认原厂，3秒5下T进入）
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1

# 仅更新程序，不启用开机钩子
powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1 -NoAutostart

# 立即回原厂并停用后续自启（不删除程序/日志）
powershell -ExecutionPolicy Bypass -File .\host\restore-stock.ps1

# SIGUSR1 维护 toggle（远程覆盖；物理 T 进入需 5 下）
powershell -ExecutionPolicy Bypass -File .\host\toggle.ps1
```

脚本不固定设备序列号：可自动选唯一在线设备，若同时有多台用 `-Serial` 指定。

设备侧：

```sh
sh /mnt/app/lvgl-port/ctl.sh status   # state / ymd / demo / adbd / robot stat
sh /mnt/app/lvgl-port/ctl.sh toggle   # SIGUSR1 维护切换，不等同于物理 T 手势
sh /mnt/app/lvgl-port/ctl.sh stop     # 恢复原厂并退出 ymd；不删除自启钩子
```

彻底回到无监督的原厂启动行为：`restore-stock.ps1` 把 `/mnt/app/run_before.sh` 移到 `/mnt/app/lvgl-port/run_before.sh.disabled`，删 `autostart.enabled`，停止 ymd。需要完整恢复原厂 USB UVC 启动方式时再正常重启一次。

## 8. 已知取舍

- 有线时 ymd 在后台会把原厂 USB gadget 切到 **ADB-only**；原厂内部 UI/触摸仍可用，但原厂 UVC 摄像头 gadget 不可用。拔线时不会运行厂商助手；停用自启并重启可完全恢复原厂 USB 行为。
- 为独占 T 键，ymd 运行期间 grab event2；原厂其他 event2 功能键也不会收到事件，直到停用 ymd 或重启。电源键 event1 仅在 managed demo 内 grab，退出即释放。
- `ymd` 依赖设备已有的 `/mnt/app/firmware/tools/set_usb_mode`；如果 OTA 改了路径/实现，需要更新并重测。本地 5 下 T 切换不依赖这个厂商脚本或 adbd。
- 这依赖 `/mnt/app/run_before.sh` 这一**原版 robotd 调用点**，不适用于作者改版 rootfs 的 `/mnt/UDISK/startup.sh` 或社区改版环境。
- `box` 参考项目未改入本工程；T10 Launcher 仍是当前 LVGL 8.2 代码。
