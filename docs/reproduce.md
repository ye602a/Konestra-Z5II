# 构建、冷启动和重验

本文复现 R105 无界面基线。需要原厂菜单、Fenestra、Hello 和交互窗口时，先完成本页第 1 节，然后转到 [Phase 5 原生菜单](native-menu.md)。两个版本分别构建，复用只读输入。

以下命令从项目根目录运行。Windows 使用 PowerShell 7。交叉编译、虚拟卡和 QEMU 使用 WSL2 Ubuntu 24.04 x86_64。所有私有输入都由调用者通过参数传入，不能写进项目或提交到 Git。不要把任何磁盘设备当作镜像路径。

## 1　环境与外部输入

使用 Python 3.12、Git、GNU tar、GCC 13、`/usr/lib/llvm-21/bin` 下的 LLVM 21.1.8、LLD、Ninja、Meson、pkg-config、GLib 和 Pixman 开发包、Python venv、zlib、libfdt、mtools。mtools 本轮为 4.0.43，使用 `mformat`、`mmd`、`mcopy`、`mtype`、`mshortname`、`mshowfat`，无需挂载真实卷。可选的原厂 UI 夹具需要 gdb-multiarch。Python 包版本见 [requirements.txt](../requirements.txt)。在已有环境里检查依赖即可，无需修改系统 Python。

```sh
set -eu
umask 077
export PYTHONDONTWRITEBYTECODE=1
export PATH=/usr/lib/llvm-21/bin:$PATH
python3 -B -c 'import capstone, unicorn, usb; print(capstone.__version__, unicorn.__version__)'
clang --version
python3 -B host/fetch.py --fetch --all
```

`host/fetch.py` 只为缺失的目录请求固定提交，遇到已有目录只验对象。`--all` 同时核对 Z6III 和 Z8 的工程参考。实际构建使用 `work/upstream/wl` 与 `work/upstream/qemu` 的 Git 对象。主仓目录和参考仓工作树均不用切换分支。上游版本在 [upstream.lock.json](upstream.lock.json)。编译和上游测试会各自解出一次临时归档。

准备外部只读文件，令 `P0`、`LI`、`POC` 分别是 WSL 绝对路径。P0 必须是 134,217,728 字节，LI 是 27,379,712 字节，PoC A 是 7,540 字节。静态核验也接受分离的完整 EG。身份检查限定软件区与模块，个体设置区不进入版本摘要。不要把未脱敏的 QEMU 串口、内存或私有文件放入仓库。

## 2　校验和构建

```sh
python3 -B tools/verify_z5ii_profile.py --p0 "$P0" --template work/upstream/wl/targets/z63-c201.json
python3 -B host/build.py --p0 "$P0"
python3 -B host/check.py --p0 "$P0" --poc "$POC" --host-only
```

本地输出位于被 Git 忽略的 `build/`。主文件清单为 `build/manifest.json`。其余包括 `FENESTRA/BOOT.BIN`、`FENESTRA/PORTS/P_D6280B.BIN`、`FENESTRA/hello.wlm`、`examples/demo.wlm`、`qemu/loader.fragment` 和 `qemu/recipe.json`。片段的偏移 4 留空，只有 QEMU 的内存映像会临时填回原指令。`--out build/check-again` 可另建输出进行逐字节复核。

## 3　构建独立模拟器

使用新目录。`/var/tmp` 可跨 WSL 空闲重启保留构建缓存。上游压缩包校验值已经固定，校验失败会在解包前终止。

```sh
LAB=$(mktemp -d /var/tmp/fenestra-z5ii-XXXXXXXX)
export LAB
curl -fL --retry 3 https://download.qemu.org/qemu-10.2.4.tar.xz -o "$LAB/qemu-10.2.4.tar.xz"
python3 -B host/build_qemu.py "$LAB" -j 8
python3 -B host/build_observer.py --lab "$LAB" --p0 "$P0"
"$LAB/qemu/build/qemu-system-aarch64" -machine nikon-z63,help | grep sd-card
```

`nikon-z63` 是补丁组沿用的机器名。`host/build_qemu.py` 对 PR #2 的固定提交依次应用 0001 至 0079，构建启用插件的 AArch64 system 模拟器。保留 `$LAB/patches_src` 以便核验虚拟 NAND 和 SNOR 辅助工具。重复启动无需重新构建。不同编译目录可能改变带调试信息的 QEMU 二进制哈希，验收要求同一批次内一致。

## 4　从空白虚拟介质冷启动

```sh
args=(--lab "$LAB" --p0 "$P0" --li "$LI" --poc "$POC")
python3 -B emulation/boot.py "${args[@]}" --mode full --seconds 100 --settle 30
python3 -B emulation/suite.py "${args[@]}" --out build/new-trials --hold 900
python3 -B emulation/replay.py build/new-trials
python3 -B host/check.py --p0 "$P0" --poc "$POC" --records build/new-trials
```

以上为 Bash。`--out` 必须是 `build/` 下的新目录。每组重建介质、创建全新客机、统计异常、重读载荷并写出独立 JSON。首例的 `--hold` 为到达终态后的秒数。`--cases full observed stock` 可用于诊断子集。整套重验要求 19 组齐全。反例通过表示在正确阶段拒绝且没有启动模块。`--observe` 只用于只读观察组和原厂对照组。

QMP 通过临时本地 Unix 套接字读取状态。主场景没有 GDB、按键注入、UI 夹具或显示就绪辅助。程序关闭后销毁本次运行的匿名映像、虚拟 NAND 和稀疏卡。回归不产生原始固件拷贝或带设备信息的串口日志。若进程被外部强杀，只核查该进程自己创建的临时目录。

### 可选的 4 GiB SDHC 测试

在上述 Bash 会话中运行下列命令。两个新增场景都使用 4 GiB 稀疏镜像。第一份文件连续分配，第二份对交替的数据簇重新布局，更新两份 FAT、清空原簇并用 mtools 回读。只操作本次创建的普通文件。

```sh
python3 -B emulation/sdhc.py "${args[@]}" --out build/new-sdhc
python3 -B emulation/replay.py build/new-trials --sdhc build/new-sdhc
```

验收要求接入容量、ADMA2 主控模式、所有数据扇区、35 秒终态与两份完整的 EL0 记录一致。重验会独立还原每个文件的扇区顺序，核对每份摘要。`host/check.py` 的 SDHC 单元测试读取随仓夹具。核对新一批 SDHC 客机时使用上一行带 `--sdhc` 的命令，要求本批次的模拟器一致。分散布局有 375 个载荷扇区位于 2 GiB 及以上。配套记录见 [连续布局](evidence/sdhc/contiguous.json) 与 [分散布局](evidence/sdhc/split.json)。

## 5　原始 SDK 测试

本轮使用 Win64 自带低地址提示的那条测试路径。WSL 内 `VC_DIR` 指向已安装的 MSVC 工具集版本目录，`KIT_DIR` 指向 Windows Kits 的 10 目录，`KIT_VERSION` 为 Windows SDK 版本。要求 WSL interop 启用。以下是可替换的标准安装示例。

```sh
export VC_DIR='/mnt/c/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207'
export KIT_DIR='/mnt/c/Program Files (x86)/Windows Kits/10'
export KIT_VERSION=10.0.26100.0
python3 -B host/test_upstream.py --lab "$LAB" --mounts --windows-r17 -j 3
```

`--mounts` 只在具备权限的隔离 mount namespace 内测试上游文件系统。`--windows-r17` 只让两份地址空间测试程序按原始 Win64 分支编译和执行，保留全部断言。Linux 原始 `mmap(NULL)` 可能超出 39 位。无 Windows 环境时可明确选择 `--low-map`，它只改临时测试副本的页表分配方式，报告里会区分两种结果。

在装有 `comtypes==1.4.13` 的 Windows Python 3.12 环境中，再从 PowerShell 7 运行 `python -B host/check_windows.py`。这八项测试包括 Linux 跳过的三个 WPD 本地测试。它们不访问相机。其他机型的真实固件并未作为本仓依赖分发。

## 6　失败时检查

检查 `results.json` 的 `failures`，再看同名记录中的 `events`、`coverage`、`first_rtos_fault`、`cpu_exceptions`、`ticks`、`control`、`port` 和 `sessions`。缺少终态、只进入一次就绪阶段、RTOS 核停止推进、模块返回不平衡、非预期日志、数据扇区缺失、载荷变化或 QEMU 异常退出都会导致重验失败。每次重跑使用新目录，保留失败记录。

## 7　v0.2.0：纯净上游 `emf37/z5ii-qemu` 与 `m2-full` / `m3-sd` 复现

`emf37/z5ii-qemu` 上游主线（`main`）现已合入 Slot 1 SDHCI/ADMA2 与菜单按键输入补丁（PR #2 / #3 / #4），`v0.2.0` 的 7 单元 `m2-full` 与纯 SD `m3-sd` 均可在**零本地补丁的纯净上游 QEMU** 上直接运行完整冷启动与图形回归。

### 7.1　构建 `m2-full`（7 单元 NOR）与 `m3-sd`（纯 SD）

```sh
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m2-full --out build/m2-full
python3 -B host/build_m1_zplugin.py --p0 "$P0" --profile m2-full --build build/m2-full \
  --out build/m2-full/konestra-z5ii-m2-full-c120.zplugin

python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m3-sd --out build/m3-sd
```

### 7.2　在纯净上游 `z5ii-qemu` 上运行 `m3-sd` 串行回归

令 `$QEMU` 指向由上游 `emf37/z5ii-qemu` 直接编译出的 `qemu-system-aarch64`，`$LAB` 指向仅含虚拟 NAND/SNOR 辅助资源的实验目录，`$G` 指向空目录用于保存对比截图：

```sh
for c in Q3-upstream-wlm Q3-scene-calib Q3-scene-interrupt Q3-menu-toggles; do
  python3 -B emulation/m2_base.py \
    --profile m3-sd \
    --case "$c" \
    --p0 "$P0" \
    --li "$LI" \
    --lab "$LAB" \
    --golden-dir "$G/$c" \
    --qemu "$QEMU"
done
```

四组用例分别覆盖：未改字节的上游便携 `wl_hello` + `wl_demo` 字符雨渲染与私有文件回读（`Q3-upstream-wlm`）、OpenVG 场景坐标与色块校准（`Q3-scene-calib`）、播放动画中连续三次 `←`/`MENU` 中断退出零残留（`Q3-scene-interrupt`），以及同卡三次冷启动切换机内 `Settings`（`VNVM.ON` / `SAFE.FLG`）并校验 exFAT 一致性（`Q3-menu-toggles`）。

### 7.3　SD 卡布局与离线诊断

```sh
python3 -B host/konestra_card_tool.py prepare-card --build build/m3-sd --card <CARD_ROOT>
python3 -B host/konestra_card_tool.py inspect-card --card <CARD_ROOT>
python3 -B host/konestra_card_tool.py verify-nvm --card <CARD_ROOT>
python3 -B host/konestra_card_tool.py diagnose-json --profile m3-sd <fx10_snapshot.json>
```

### 7.4　`v0.3.0` 9 单元单底座（`m4-furrykon`）构建与配对 SD 升级

设 `$FK_LOADER` 指向双许可的 [FurryKON `z5ii/sd_loader`](https://github.com/ye602a/FurryKON/blob/main/z5ii/sd_loader/LICENSE-DUAL.md) 目录（7 个 SHA-256 锁定输入，`host/m4_build.py` 自动校验）：

```sh
FK_SD_LOADER="$FK_LOADER" python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m4-furrykon --out build/m4-furrykon
python3 -B host/build_m1_zplugin.py --p0 "$P0" --profile m4-furrykon --build build/m4-furrykon \
  --out build/m4-furrykon/konestra-z5ii-m4-furrykon-c120.zplugin
```

> **配对升级约束**：`v0.3.0` 精简了 `BOOT.BIN` 内休眠 Core 结构体布局并改为动态 Worker 表，`FENESTRA/BOOT.BIN` 与 `FENESTRA/PORTS/P_D6280B.BIN` **必须成对替换**，严禁与旧版 `v0.2.0` 或不同配置混用。
