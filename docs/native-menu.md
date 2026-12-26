# Z5II C 1.20 原生菜单与 Hello

这套构建只在 QEMU 中使用。原厂 APPMENU 负责页面、选中行、文字、事件、返回和合成。预览的影像输入是合成平场。主机呈现客机扫描输出，通过虚拟机身 MCU 发送开关帧。所有 PNG、显示缓冲区及私有输入均保存在源码树外。不要将构建物用于实体相机。

## 在窗口里操作

首次看到 `Ready` 后按下表操作。一次按一个键，等待画面更新和控件重新点亮。首次 MENU 要经过原厂的预览转场，可能需要数秒。重入时客机会记住上次的标签和选中行。

| 当前画面 | 操作 | 预期结果 |
|---|---|---|
| 拍摄预览 | M 或 Esc | 首次显示照片拍摄菜单 26 |
| 照片拍摄菜单 | ← 然后 ↓ 四次 | 进入标签栏 1，选中扳手 |
| 扳手标签 | → | 进入设定页 663，首项 Fenestra |
| 设定页首行 | →，再 → | 进入 Fenestra 1458，随后到 Hello module 1588 |
| Hello 的 Press 行 | Enter、空格或 → | 激活一次，松键后出现新计数 |
| Hello 或 Fenestra | ←，或 ↓ 到 Back 后按 OK | 返回上级 |
| 设定页 | M 两次 | 先回到标签，再回到预览 1590 |
| 重进后停在 Back | ↑ | 回到第一行 |
| 任意已就绪画面 | F12 | 保存原尺寸 PNG 到本轮输出目录 |
| 关闭窗口 | Ctrl+Q 或关闭按钮 | 结束 QEMU，保存 `window.json` |

Enter 是 OK，空格是多重选择器的中央键。也可点击侧栏。横屏只改变仿真 IMU 的重力输入。窗口放不下全尺寸时使用每隔一行、每隔一列取一个像素的半尺寸显示。F12 总是保留 1280×960 原图。自由操作没有固定结局，`window.json` 不等于脚本验收通过。

## 空闲时的两种状态

交互窗口默认等待 30 秒无操作后由主机请求 QEMU 暂停。侧栏显示 `VM paused`，下一次按键恢复同一客机并只发送该键。F12 可以在暂停时保存当前原帧。该行为只用于自由窗口，不会更改客机设置。PowerShell 的 `-IdlePauseSec` 或 Python 的 `--idle-pause` 可以指定 5 到 45 秒，0 表示不暂停。

若希望原厂菜单定时器持续计时，使用 0。当前输入的原厂菜单自动关闭时间为 1 分钟。关闭通知后可能仍显示最后一帧。窗口检测到关机通知、电源保持线释放或由 0 到 1 的客机关机请求后，侧栏显示 `Camera off` 并禁用开关。此时关闭窗口，重新启动一轮。关闭观察插件时通过 QMP 每 250 ms 抽查一次关机请求字节的变化。所用[上游板级模型](https://github.com/emf37/z5ii-qemu/pull/2)没有模拟待机后的 MCU 上电恢复。不要把暂停虚拟机、退回拍摄预览、客机关机和退出窗口视为同一事件。

[定时器对照](evidence/menu/r106/accept.json)在新的临时客机内经过自定义设定页 389、定时页 394、c3 页 428 和 Menus 页 430。确认 20 秒或 5 分钟前核对选中行与完整 RGB 摘要。1 分钟对照由原厂设定页和 Hello 页分别触发。5 分钟组保持 100 秒无输入，检查中间没有暂停，中央键仍可使计数从 1 变 2，最后回到预览。只验证这段停留，没有测量 5 分钟设置的最终关机时刻。

## 从干净目录复现

先按[环境与外部输入](reproduce.md)第 1 节核对只读上游、Python 依赖及 mtools。额外需要 libpng、GLib 开发包与 pkg-config。窗口和全套测试需要 Python Tk 8.6 和可用的 X 显示器，例如 WSLg 或 Xvfb。用单独的 WSL 目录，不复用基线 QEMU 构建。以下为项目根目录下的 Bash，`P0`、`LI` 和 `POC` 是外部只读文件，`PRIVATE` 是已存在的私有输出父目录。

```bash
set -eu
umask 077
export PYTHONDONTWRITEBYTECODE=1
: "${P0:?}" "${LI:?}" "${POC:?}" "${PRIVATE:?}"
LAB=$(mktemp -d /var/tmp/fenestra-menu-XXXXXXXX)
RUN=$(mktemp -d "$PRIVATE/menu-XXXXXXXX")
python3 -B host/build.py --p0 "$P0" --menu
python3 -B host/check.py --p0 "$P0" --poc "$POC" --build build/ui --host-only
curl -fL --retry 3 https://download.qemu.org/qemu-10.2.4.tar.xz -o "$LAB/qemu-10.2.4.tar.xz"
python3 -B host/build_qemu.py "$LAB" --menu -j 8
python3 -B host/build_observer.py --lab "$LAB" --p0 "$P0" --menu --timers
args=(--lab "$LAB" --p0 "$P0" --li "$LI" --poc "$POC")
python3 -B -u emulation/native_menu.py "${args[@]}" --window --landscape --out "$RUN/play"
```

以上参数启用完整卡。`--mode stock` 使用未改动的原厂 EG，`--mode omit-hello` 和 `--mode bad-hello` 分别缺失和损坏固定模块。后三者只有原厂菜单。`--no-observe` 关闭只读插件。`--multi` 启用多线程 TCG。合成输入、VR 完整性、输出格式和模块身份均校验，禁止将另一个版本的模板直接套入。

Windows 入口需要 pwsh 7.3+。`$P0`、`$LI`、`$Poc`、`$OutputPath` 为 Windows 路径。`$Lab` 为上面独立的 WSL 路径，输出为全新的仓库外目录。如果依赖安装在另一个隔离目录的 `py` 和 `deps/usr/bin` 下，可用 `-Dependencies` 指向该 WSL 目录。

```pwsh
& ./host/start_menu.ps1 -P0 $P0 -LI $LI -Poc $Poc -Lab $Lab -OutputPath $OutputPath
```

默认使用横屏交互窗口。`-Portrait` 保留默认竖拍姿态，`-Run Sequence` 自动走固定路径，`-Run WindowTest` 验证隐藏窗口控件。每次调用均需全新的输出目录。

## 复查与验收

仅检验随仓数值记录，无需私有输入或第三方 Python 包。R105 的原始回归与 R106 分别验收。

```bash
python3 -B emulation/menu_accept.py
python3 -B -m unittest discover -s tests -p test_menu.py
python3 -B emulation/replay.py --sdhc docs/evidence/sdhc
```

新一轮 13 组冷启动使用 8 组带预览的实验和 5 组无传感器对照。每组有独立 QEMU、NAND 和 FAT32。以下命令沿用刚才的 `args` 和 `RUN`。

```bash
python3 -B -u emulation/menu_suite.py "${args[@]}" --out "$RUN/suite"
python3 -B emulation/menu_replay.py --new-suite --images "$RUN/suite" --scanout "$LAB/scanout"
python3 -B -u emulation/native_menu.py "${args[@]}" --landscape --cycles 10 --hold-ms 160 --out "$RUN/cycles"
python3 -B -u emulation/native_menu.py "${args[@]}" --landscape --cycles 10 --hold-ms 100 --multi --no-observe --out "$RUN/cycles-mt"
for f in ambient hot; do
    python3 -B emulation/menu_thermal.py "${args[@]}" --fixture "$f" --out "$RUN/$f"
done
for f in stock hello 20s 5m; do
    python3 -B emulation/menu_delay.py "${args[@]}" --fixture "$f" --out "$RUN/c3-$f"
done
```

还可以在专用 Xvfb 中驱动可见窗口。该测试只回读自己创建的 Tk 窗口，需要 X11 开发包。手工启动时不需要此辅助程序。可设置 `Z5II_PANEL_PAUSE_SECONDS=90` 在预览和第一次激活后另停留 90 秒。单独设置 `Z5II_PANEL_END=paused` 配合 `--idle-pause 5` 或 `Z5II_PANEL_END=standby` 配合 `--idle-pause 0`，可检查暂停和关机提示出现后直接按 Ctrl+Q。

```bash
gcc -std=c11 -Wall -Wextra -Werror -O2 tests/window_readback.c -o "$LAB/readback" $(pkg-config --cflags --libs x11 glib-2.0 libpng)
export Z5II_WINDOW_READBACK="$LAB/readback"
xvfb-run -a -s '-screen 0 1920x1200x24 -nolisten tcp' python3 -B tests/drive_panel.py "${args[@]}" --window --out "$RUN/large"
xvfb-run -a -s '-screen 0 1366x768x24 -nolisten tcp' python3 -B tests/drive_panel.py "${args[@]}" --window --landscape --out "$RUN/small"
```

持有原始 R106 私有证据时，可在没有显示服务器的机器上离线重算像素。`PHASE5` 指向含 `runs`、`r106`、`thermal` 和 `display` 的父目录。此处 `scanout` 只做 PNG 读取，不依赖 QEMU。也可用 `LAB=$(mktemp -d)` 新建仅用于离线检查的目录。

```bash
gcc -std=c11 -Wall -Wextra -Werror -O2 emulation/scanout.c -o "$LAB/scanout-replay" $(pkg-config --cflags --libs glib-2.0 libpng)
gcc -std=c11 -Wall -Wextra -Werror -O2 tests/panel_compare.c -o "$LAB/panel-check" $(pkg-config --cflags --libs glib-2.0 libpng)
python3 -B emulation/menu_accept.py --images "$PHASE5" --scanout "$LAB/scanout-replay" --panel-check "$LAB/panel-check"
```

## 从零栈定位到可见页面

1. **MCU 传输。** 早期合成回报在 50 μs 间隔下会丢 RX 边沿。队列中已有帧且位置为零，客机收不到新的按键。`host/qemu_menu.py` 将相邻回报间隔调整为 5 ms，等待接收端使能。只有完整帧尚未传输第一个字节时，才允许在 50 ms 后重发同一请求边沿，最多八次。部分传输不重置。按住时间从 256 字节传输完成后计算。
2. **原厂状态机。** 缺少成像输入时，MENU 已送到 APPLV 也可能不转场。观察到 `0x40412F80` 的就绪检查、`0x4041304C` 的模式分流、`0x404AE49C` 附近的标志 0x27 查询以及 `0x40432B8C` 的最终决定。通过五次原厂冷启动分离掩码 0、17、18、3、19。只有 19 在这条诊断路径建栈，深度从 0 变成 2。检查点见 [原始对照](evidence/menu/gates.json)。
3. **预览和输出。** 正式路径关闭就绪辅助，保持 VR 输入原样。使用已有软件成像模型和 640×480、12 位、样值 256 的合成平场。补齐合成 MCU 路径的板级 GPIO 输入，避免误报第二卡槽。为实际观测到的 op 2 竖向提交增加受尺寸、步长、起点和地址模式限制的坐标变换。原始预览输出未应用显示 LUT。待半按状态解除并出现空闲预览，再送首个 MENU。进入应用管理器的调用者返回地址为 `0x40417480`，不同于诊断路径的 `0x40432C14`。
4. **早期关机。** I²C bank 3 的 0x48 与 0x38 共用触控寄存器，0x48 在这份固件中被当作 12 位有符号采样端点。四次平均超过 1068 后，原厂代码走原因 3 关机。仅在模拟板上分离 0x48 寄存器 0、1，普通码 400，过热对照 1085。保留原厂保护。见 [46 轮采样](evidence/menu/power-series.json)、[普通](evidence/menu/power-ambient.json)和[过热](evidence/menu/power-hot.json)对照。
5. **退出。** 真实预览路径下 APPLV 的 1590 页占 1 层。首次菜单 26 占 2 层，左键到标签 1 占 1 层，进入设定、Fenestra、Hello 后深度依次为 2、3、4。退出要求 APPMENU 发出切换、APPLV 恢复、页号回到 1590、扫描序号和时戳推进、RGB 回到预览。无传感器时栈清空可能仍残留菜单像素。

## 端口如何工作

- `host/menu_profile.py` 在编译时检查 96 字节页槽、导航事件前缀和终止项、重绘函数摘要，使用固定 SDK 的 ELF 符号确定示例状态单元。运行时再检查根指针、页面 663 的 51 个描述行、未使用的 1458 和 1588 页。原厂在本机状态下筛出 40 个可见行，增加一个入口后显示 41 个。
- `port-z5ii/menu.c` 在本次客机的 Pool 0 中保留 7,313,402 字节。只在客机内扩展 29 组文本资源，保留 3015 个原始 ID 的索引语义，各追加 4 个 UTF-16 标签。以 Core 的 `fx_native_text_bank_create`、`fx_native_menu_build` 和 `fx_native_menu_link` 生成菜单。持有 GUI 锁时复核空槽与空闲状态，最后发布扩展描述符。菜单接入不再增加代码段改写。
- 标题和动作名称来自未修改的 [Hello 示例](https://github.com/WonderLantern/Fenestra/blob/5e19c9614639404f9de38d752e8d8ab61d6b0a0a/examples/hello/module.c)。`fx_ui_route_observed` 将当前控件、修订号与激活事件交回 Core。单独的原生任务持有 EL0 会话，核对事件和序号。每次激活多两次服务返回，读取已固定构建的 `stage` 和 `presses`，校验计数后才重绘。页面上的数字由移植层附加，示例自身不输出计数文本。
- 松键事件 677 由 GUI 任务处理，短按最多让出 10 个 RTOS tick，等到 EL0 实际消费。更新当前行后调用原生重绘并提交。无按键时工作任务每 5 个 tick 检查一次。首次打开、重入、上移、下移、右键激活、左键返回、Back 行及 MENU 退出均有单独验收。
- `emulation/menu_replay.py` 重新核验传输、菜单栈、页面和插件记录、EL0 返回、绘图统计、预览帧与 IRQ。无探针组依靠 QMP 读取客机数据和硬件模型日志。PNG 不在源码包中，仅凭数值记录不能独立重建实际图像。

## 验收边界

[离线复核记录](evidence/menu/r106/accept.json)包括 749 张固定脚本帧、78 张 c3 测试帧和 31 张额外的 Windows 启动脚本帧。自由窗口另核验 72 张 F12、54 张窗口图和 2 对暂停图。关闭测试另核验 3 轮，每轮 11 对按键窗口图和 1 对最终画面。验收时逐张读回 PNG，计算 RGB 并比较相机区域。缺少私有图片时仅核验数值，输出中 `private_png`、`decoded`、`window_pixels` 会标成 false。构建和调用检查见[主机全量](evidence/menu/r106/all-host.json)和[菜单版主机检查](evidence/menu/r106/ui-host.json)。两者有重叠。

[最终 13 组](evidence/menu/r106/results.json)和[早期 13 组](evidence/menu/results.json)独立留存。前期的多线程无传感器对照中有一次没有发布扫描帧，[原始失败记录](evidence/menu/r106/preflight/gate-0.json)保留失败判定。最终无传感器对照固定单线程。另一次第 4 轮重入的光标记忆使最初的脚本假设失败，脚本现在核验记忆的 Back 行，再主动按上键。关闭测试曾出现模拟器进程正常退出但窗口断言失败，见[负例](evidence/menu/r106/preflight/board-only-test.json)。关闭探针后单靠板级电源保持线无法稳定显示关机提示。复测在监测到 0xA03385470 从 0 变为 1 后禁用控件，并且直接关闭正常，见[回执](evidence/menu/r106/close/standby-no-probe/window.json)。合成环境的结果不代表实机稳定性。

当前只支持已固定的 Hello 控件结构和二进制身份，另一个 PoC 只做只读服务检查。没有通用模块菜单浏览器、热卸载、实机资源回收或硬件验证。退菜单时保留会话，以便重进继续使用。销毁虚拟机才释放整次运行的资源。相机图像、按键时延、热模型和功耗均不构成实机指标。
