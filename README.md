<p align="center">
  <img src="docs/assets/konestra_hero_banner.png" alt="Konestra-Z5II — Lightweight Fenestra v1.0 Fixed-Veneer Base & Photographer UX Suite for Nikon Z5II" width="100%" />
</p>

<p align="center">
  <a href="#verified"><strong>实机验收</strong></a> ·
  <a href="#architecture"><strong>架构与模块</strong></a> ·
  <a href="#quickstart"><strong>构建与卡工具</strong></a> ·
  <a href="docs/reproduce.md"><strong>上游 QEMU 复现</strong></a> ·
  <a href="NOTICE.md"><strong>许可与致谢</strong></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Branch-exp%2Fv0.7.0--r5--preview-D97706?style=flat-square&labelColor=17171A" alt="exp/v0.7.0-r5-preview" />
  <img src="https://img.shields.io/badge/Stable_Baseline-v0.5.0--beta.1_(C_1.20_Verified)-245943?style=flat-square&labelColor=17171A" alt="v0.5.0-beta.1 Hardware Verified" />
  <img src="https://img.shields.io/badge/NOR_Footprint-24U_Preview_%7C_6U%2F10U_Base_(U29=0B)-2C3E4A?style=flat-square&labelColor=17171A" alt="24U Preview or 6U/10U Base U29=0B" />
  <img src="https://img.shields.io/badge/Clean--Room-0_Vendor_Bytes-3F3F46?style=flat-square&labelColor=17171A" alt="Clean-Room 0 Vendor Bytes" />
  <img src="https://img.shields.io/badge/License-PolyForm_NC_1.0_%2B_Commercial_Photo-6B5B45?style=flat-square&labelColor=17171A" alt="PolyForm NC 1.0 + Commercial Photography" />
</p>

# Konestra-Z5II

> [!CAUTION]
> **实验预览分支：`exp/v0.7.0-r5-preview`（24U NOR + R5 纯 SD 全面加固 · QEMU-0091 全套通过 · 尚未真机实测 · 征集实测反馈）**
>
> 本分支为 `Konestra-Z5II v0.7.0 R5` 的公开洁净室源码预览（较 `v0.5.0-beta.1` 与 `exp/v0.6.0-rc3-r4` 修复并升级了大量问题），面向**已具备 Nikon Z5II（`C 1.20`）完整 128 MiB NOR 备份、熟悉 ZFlashCore `revert` 恢复流程**的开发者与进阶同好协助实机测试。**请勿刷入唯一主力干活机；`main` 仍保留最近一版实机验证的 `v0.5.0-beta.1`。**
>
> - **本分支核心升级（已通过主机 ASan/UBSan + ARM64 Unicorn + `z5ii-qemu` 补丁 0091 全套 `dev/film/af/nofont/ui` 及双槽退卡回读回归，尚未上物理 Z5II 实机）**：
>   1. **Emulora 1.5 胶片全面修复与提质**：补齐 Z5II MIPU 双组 32 扇区调色板（Set 0 + Set 1）发布与还原 + 重拟合 10 款胶片（平均 OKLab 误差 `-65.6%`、Tri-X 400 黑白残余彩度 `0.000`）+ 优化校准快捷键直切胶片 UI；
>   2. **全 10 槽 NPU 通用纯 SD 热替换 + 原生 `BH-02e` 同眼去重**：保留 Slot 9 (`754`) 满血 5 层 FurryKON 配套，同时开放原厂 0–8 槽（含 Slot 8 `744` 鸟类槽 `FurryKON-744 v2`）零 SNOR 双副本 SD 热切，内置错误复位先还原守卫与拔卡秒回原厂；
>   3. **底层可靠性与内存大加固**：`ZCFG` 40 B 原子防丢配置（`.NEW`/`.BAK` 自愈 + IEEE CRC32 + 128-bit SD CID 绑定）、关机防卡死超时保护、无外置字库自动回退英文帮助（0 缺字）、`W2-4` 过片音（`U243`，当前为静音校验态）改 2 KiB 流式解码省 `129 KiB` Pool 0 RAM + 250 Hz 高通与 `-6 dBFS` 软限幅；
>   4. **R4 稳定性与无线快传**：30 秒长曝光透明清屏、热唤醒菜单与 AF 恢复、原生 9 档网格、电量 % / 焦距 HUD、自动拉起原厂 Wi-Fi 的 BORROW 无线快传（`SAFE.FLG` / 拔卡一键退回原厂）。
> - **期待反馈**：欢迎在 Issue 中回报真机实测结果（Pass/Fail）、双卡 CID 行为、Emulora 1.5 直出色彩、10 槽/`744 v2` 热切体验，并附 `FX11 / M5A1 / BHP1` 诊断快照。

**基于 [Fenestra v1.0](https://github.com/WonderLantern/Fenestra/tree/release/v1.0) 的 Nikon Z5II（`C 1.20`）极简固定跳板底座、纯只读卡载插件运行时、胶片色彩与摄影师效率套件及通用 AI 主体识别承载。**

> [!NOTE]
> **版本与验证边界说明**
> - **`main`（`v0.5.0-beta.1` Pre-release）**：最近一版已完成物理 Z5II `C 1.20` 多轮实机验证的极简底座（`6U/10U` 与 `12U` 活体共存），适合作为对照基线。
> - **当前分支（`exp/v0.7.0-r5-preview`，`24U`）**：已整合 Wave 2 核心体验（Emulora 1.5、原生 9 档网格、HUD、无线快传 BORROW、全 10 槽 NPU 纯 SD 热替 + 原生 `BH-02e` 与 `ZCFG` 原子配置），并在主机 ASan/UBSan、ARM64 Unicorn 与上游 `z5ii-qemu`（补丁 `0091`）全套回归中通过，**目前正等待实机验收与社区反馈**。日常商业干活或单机主力摄影师请勿作为稳定正式版刷入。

> **为什么叫 Konestra？**
> 名称取自目标机身品牌 **Nikon** 的尾音 `KON`（同时呼应作者个人独立维护的开源对焦项目 [FurryKON](https://github.com/ye602a/FurryKON)），加上 `nest` 与 **`Fenestra`**，意为基于 Fenestra v1.0 体系为 Z5II 打造一座安全、克制、标准的通用插件「巢/窗」。**本项目为社区第三方非官方独立开源项目，与 Nikon / RED 没有任何官方合作、关联或背书**；且与特定拍摄题材完全解耦——**面向所有 Nikon Z5II 摄影师**，机身设定菜单保留上游统一的 **`Fenestra`** 入口以遵循社区跨机型使用习惯。

> **100% Clean-Room 声明**
> 本仓库**不含**任何 Nikon 专有固件字节、加密密钥、预编译 `.zplugin` 刷机包、AI 模型权重或设备序列号。所有面向相机的差分包均需由开发者在本地基于自己只读提取的 Z5II `C 1.20` 备份离线生成。刷写固件存在变砖风险，请务必保留完整原始备份并具备硬刷恢复能力。

---

<a id="verified"></a>

## 一、物理 Nikon Z5II `C 1.20` 实机验收现状（`v0.5.0-beta.1`）

在保留全部 6 套历史配置（`m1-core` / `m1-menu` / `m2-dynamic` / `m2-full` / `m4-furrykon` / `m5a-furrykon`）冷构建逐字节兼容（`cmp=0`）的基础上，`v0.5.0-beta.1` 完成了 **纯只读 `U31` 固定跳板架构重构** 与 **Wave 1 摄影师实用体验套件** 的物理 Z5II `C 1.20` 全链路实机闭环：

| 配置 / 特性 | 物理 Z5II `C 1.20` 实测结果 | 说明 |
| :--- | :--- | :--- |
| **极简固定跳板底座（`v050-prod-release` 6U / `v050-prod-dev` 7U）** | 仅修改 **6U Release `[31, 46, 51, 207, 214, 215]`** / **7U Dev（加 `U128` USB 诊断）**；`U29 = 0 B`；实机 `Pool 0 = 9,312,384 B`（`v5-eb96e3e6`，`revertable=yes`） | **纯只读 `U31` 加载器**：开机零写入任何临时引导标记文件（彻底规避旧版真机 `B_D6280B.FLG` 创建误判）；`SAFE.FLG` 急停与无卡 5 秒冷启实机全通 |
| **Wave 1 摄影师套件（`v051-wave1-release` 10U / `v051-wave1-dev` 11U）** | 在 6U/7U 底座上仅增 **`+4U`（`U60 / U71 / U98 / U228`）**；实机 `Pool 0 = 9,311,680 B`，`Port: phase=5 fault=0`，`Menu: task_err=0`（`v5-47aeb2eb`） | Release / Dev 严格分离，全部功能通过纯 SD `P_D6280B.BIN` 承载，后续微调免进 SAPP、免重刷 NOR |
| **双语精简 6+1 菜单（简中 0 缺字）+ `UX.CFG` 持久化** | 简体中文 / 英文自动随系统语言切换，逐字校验 Z5II 原厂 `hif 01` F2 字库（937 字）**全页 0 缺字、0 占位符**；关机断电后全部开关自动恢复 | 拔卡实测 `FENESTRA\UX.CFG` 精确 16 B（`UX51` + CRC32 校验），零临时文件残留；Dev 档附带原生 `屏幕测试 (Demo)` 与诊断页 |
| **`U98` 全局 QWERTY 英文键盘** | 物理 Z5II 实机正常切换与输入，**PASS** | 自动保留文件名、十六进制与 IP 地址等专用原厂键盘 |
| **`U60` 隐藏 20 个多余创意优化校准 + 原地热拔还原** | 物理 Z5II 实机隐藏 20 项生效；在优化校准列表页内**原地物理热拔 SD 卡**零死机零花屏，重进菜单自动完整还原全部 20 项，**PASS** | 极大缩短优化校准列表滚屏距离 |
| **`U71` 构图参考线（2.39:1 / XPan / 0.618）** | 物理 Z5II 实机显示正常、零崩溃，**PASS** | *(已知体验局限：当前需配合原厂 1:1 网格并在 Fenestra 切换预设；计划在后续 Wave 2 升级为纯内存解锁原厂 `d16/g17` 全部 9 档网格)* |
| **`U228` 拍照 2A 预览色表（`PHOTO.2A` 原生自然变色）** | **Round 5 纯 SD 实机终验 PASS（0 闪烁、0 残影）**：M 档固定曝光/WB + 原厂「自然 (Neutral)」实机稳定变色，Dev 5 数 **`1153 / 780 / 2`**（已替换稳停极小值不再暴涨），关闭/切标准瞬间干净还原 | 彻底修复早期局部更新帧（`+0x54/+0x55/+0x57`）误触发退防导致的画面高频闪烁 |
| **12U 活体单底座（`m5a-furrykon`，`m5-421900f1`）** | 物理 Z5II Stage 2 **6/6 全满贯 PASS**：4 枚狼头图标清晰无花屏、活体热切、热拔卡瞬间回退原厂、Safe Format v2 格式化后重启 100% 自动复激 | *(已知局限：菜单文字标签仍显示“飞机”、热拔卡后 LiveView 狼头需进一次菜单触发重绘、旧 `M5A1` 未投影 `BH-02d` 直读计数)* |
| **Safe Format v2、29 语言与便携 WLM 运行时** | 延续 `v0.2.0 / v0.3.0` 全部实机验证成果（Safe Format v2、双卡槽 `A:/B:`、29 语言、上游 `--portable 0x370000` `wl_hello`/`wl_demo`、物理 LCD 与 EVF OpenVG 渲染） | 纯 SD `BOOT.BIN` 与 `P_D6280B.BIN` 须成对升级 |

### 物理与纯净上游 QEMU 真实界面（Nikon Z5II `C 1.20`）

<table>
  <tr>
    <td width="33.3%"><img src="docs/assets/qemu_01_setup_fenestra.png" alt="Z5II 设定菜单首项 Fenestra" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_04_settings_active.png" alt="机内 Settings 实时状态与安全开关" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_05_demo_matrix_rain.png" alt="上游未改字节 wl_demo 实时 OpenVG 绿字字符雨" width="100%" /></td>
  </tr>
  <tr>
    <td align="center"><sub><b>① 设定菜单首项接入</b><br>保留全部 51 项原厂设定，解锁 29 语言</sub></td>
    <td align="center"><sub><b>② 机内精简设置页</b><br>支持简体中文 / 英文与 <code>UX.CFG</code> 持久化</sub></td>
    <td align="center"><sub><b>③ 上游原包 OpenVG 字符雨</b><br>纯净上游 QEMU 与物理 Z5II 后屏均已实证</sub></td>
  </tr>
</table>

### 明确边界与安全红线（测试前必读）

1. **仅限 Nikon Z5II `C 1.20`**：构建与打包器强制校验 BootLoader Units `0..13`、原厂 EG SHA-256（`d6280b26...6c44c`）及全部挂钩点前像；不匹配固件一律拒绝生成。
2. **明确属于 Pre-release 测试态**：虽然上述主路径已在作者个人单台 Z5II `C 1.20` 实机通过，但**尚未完成多机身、多镜头、长周期高强度实拍稳定性认证**；Wave 1 的 `U71` 构图线体验（需配合原厂 1:1 网格）与 `12U` `m5a-furrykon` 已知展示细节将在后续版本继续打磨。
3. **成对升级原则**：更新 SD 卡运行时时，请确保 `FENESTRA/BOOT.BIN` 与 `FENESTRA/PORTS/P_D6280B.BIN` 来自同一次构建输出；纯 SD 增量修复只需替换 `P_D6280B.BIN`（前提是 NOR `.zplugin` 与 `BOOT.BIN` 哈希一致）。
4. **刷机、回退与紧急救砖铁律**：通过 [AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore) 刷入生成的 `.zplugin` 时，请使用 **Slot 2（卡槽 2）+ MBR 分区 + FAT32 + 根目录唯一 `SAPPLED.BIN`**，换底前先 `revert` 回纯净原厂并确认 `revertable=yes`；**严禁执行 `history purge`**。**紧急救砖提示**：如因异常写入导致拨电源 `ON` 无响应，请将电源开关保持 **`OFF`** → 插好 **Slot 2** 救援卡 → **先按住「监视器模式键 M（取景器左小键）+ AF-ON + 快门全按」再装入电池**保持数秒，即可直接唤醒 SAPP 恢复原厂备份。

---

<a id="architecture"></a>

## 二、架构与核心模块

<p align="center">
  <img src="docs/assets/konestra_architecture.png" alt="Konestra-Z5II 4-Layer Card-Boot Runtime Architecture (FPW UIKit)" width="100%" />
</p>

| 目录 / 模块 | 说明 |
| :--- | :--- |
| **`port-z5ii/v050/`（v0.5.0 固定跳板 + Wave 1）** | 纯只读 `U31` 加载器、`veneers.S` 固定跳板、`wave.inc` / `wave_pages.inc` 双语 6+1 菜单、`ux_config.inc`（`UX.CFG` 16 B CRC32 持久化）、`preview.inc`（`U228` 2A 预览色表 Round 5 条件校验）、`picture.inc`（`U60` 隐藏创意 20 + 热拔还原）、`pool0_arbiter.h` 与健康守卫 |
| **`port-z5ii/`（底座运行时 & `m3-sd` & `m5a` & `zsp`）** | 脱敏诊断（`m1_fx10.c`）、Safe Format v2 与双卡槽 `A:/B:`、29 语言解锁、社区便携 `0x370000` 服务（`m3_services.c`）、线程安全 OpenVG 场景绘制（`m3_display.c`）、`m5a/` 12U 活体共存与 `zsp/` 多主体目录支持 |
| **`host/`** | 锁版本上游拉取（`fetch.py`）、`v050.py` / `v051.py` 固定跳板与 Wave 1 构建器、`sc_font.py`（F2 937 字库零缺字静态门禁）、`build.py` / `build_m1_zplugin.py` SAPLUGIN v6 离线打包器、`konestra_card_tool.py` 与支持 `v5-` 标签的 `fx10_diag.py` |
| **`targets/z5ii-c120.json`** | Z5II `C 1.20` 目标清单（详见 [docs/template.md](docs/template.md) 与 [docs/coverage.md](docs/coverage.md)） |
| **`emulation/`** | 基于纯净上游 `emf37/z5ii-qemu` 的无界面冷启动、原生菜单、Wave 1 菜单与 Neutral 2A 局部更新帧回归脚本（`v050_guest.py`、`v051_menu.py`、`m2_base.py`、`m3_hardening.py`） |
| **`tests/`** | 双模式（`-B` / `-OB`）全量主机单测、Unicorn ARM64 指令与 ABI 校验（`v050_arm64.py`、`v051_arm64.py`、`v051_abi.py`）及 GCC 13 ASan/UBSan/LSan 测试 |

---

<a id="quickstart"></a>

## 三、快速开始：离线构建、卡工具与只读诊断

### 1. 环境准备（WSL2 Ubuntu 24.04 x86_64）

需要 Python 3.12、Git、GCC 13、LLVM 21.1.8（`/usr/lib/llvm-21/bin`：`clang`、`ld.lld`、`llvm-objcopy`、`llvm-nm`、`llvm-readelf`、`llvm-size`）与 [requirements.txt](requirements.txt) 中的依赖（`capstone`、`unicorn` 等）。详细环境与纯净上游 `emf37/z5ii-qemu` 复现步骤见 [docs/reproduce.md](docs/reproduce.md)。

构建 v0.7.0 的 `v060-dev`、`v060-release` 时，`PATH` 中还需有 `clang-18`（本次验证为 18.1.3）。仅 `bh02e.c` 使用它，链接后会核对 U31 内 800 字节的 BH-02e 与实验版哈希是否一致。

```sh
export PYTHONDONTWRITEBYTECODE=1
export PATH=/usr/lib/llvm-21/bin:$PATH
python3 -B host/fetch.py --fetch --all
```

### 2. 构建当前预览版（`v0.7.0 R5 · 24U`）与 `v0.5.0-beta.1` 基线

设 `$P0` 指向你从自己 Z5II `C 1.20` 只读备份的 `134,217,728 B` 完整 NOR 镜像：

```sh
# 推荐（当前实验预览分支）：v0.7.0 R5 完整版（24U Release / Dev）
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile v060-release --out build/v060-release
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile v060-release \
  --build build/v060-release \
  --out build/v060-release/v060-release.zplugin

# 开发者联机诊断档（含 U128 FX11/M5A1/BHP1 USB 遥测与诊断页）
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile v060-dev --out build/v060-dev
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile v060-dev \
  --build build/v060-dev \
  --out build/v060-dev/v060-dev.zplugin

# 历史基线（v0.5.0-beta.1）：Wave 1 摄影师套件（10U Release / 11U Dev）或极简底座（6U / 7U）
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile v051-wave1-release --out build/v051-wave1-release
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile v051-wave1-release \
  --build build/v051-wave1-release \
  --out build/v051-wave1-release/v051-wave1-release.zplugin
```

*(历史 `v050-prod-*` / `v051-wave1-*` / `m2-dynamic` / `m2-full` / `m3-sd` / `m4-furrykon` / `m5a-furrykon` 构建入口均完整保留，并保持逐字节 `cmp=0` 可复现。)*

### 3. 渐进上机验证铁律 & 诊断工具

首次上机测试请始终严格遵守三步安全流程：
1. **无卡开机冒烟**：刷入 `.zplugin`（先 `revert` 旧版回原厂）后拔卡开机 5 秒，确认取景与关机完全原厂正常；
2. **带卡冷启检查**：拷入 `FENESTRA/BOOT.BIN` 与 `FENESTRA/PORTS/P_D6280B.BIN`，开机验证 `MENU → 设定 → Fenestra`；
3. **急停验证**：放入 0 字节 `SAFE.FLG`（或机内开启 Safe Mode）确认重启立刻完全退回原厂。

```sh
# 洁净室与许可合规审计（无需任何私有输入）
python3 -B tools/audit_cleanroom.py

# 全套主机单测（-B / -OB 双模式；传入 Z5II_P0 时额外核验全部 C 1.20 固件前像）
python3 -B -m unittest discover -s tests -p 'test_*.py'
python3 -OB -m unittest discover -s tests -p 'test_*.py'

# FX10/FX11 诊断协议离线自检（支持 v5- 构建标签；Windows 联机时传入 --bridge-exe）
python3 -B host/fx10_diag.py --demo
```

---

## 四、开发路线图与共建倡议

> 为保证透明，下文严格区分 **已物理真机验证**、**当前实验预览（待真机复验）** 与 **后续规划方向**。欢迎在置顶共建贴 **[#1 欢迎一起建设 Nikon Z5II 的 Fenestra 开放插件生态](https://github.com/ye602a/Konestra-Z5II/issues/1)** 交流反馈！

- **已实机验证（`v0.1.0` → `v0.5.0-beta.1` · `main`）**
  - 纯只读 `U31` 极简固定跳板底座（6U Release / 7U Dev、`U29 = 0 B`、Safe Format v2、`UX.CFG` 持久化、`SAFE.FLG` 急停）；
  - Wave 1 摄影师体验套件（10U/11U：简中 0 缺字双语 6+1 菜单、`U98` QWERTY 键盘、`U60` 隐藏创意 20 + 热拔还原、`U71` 构图线、`U228` 拍照 2A 预览色表 Round 5 零闪烁）；
  - 12U 活体单底座（`m5a-furrykon` 6/6 全满贯）及全部历史底座逐字节兼容。
- **当前实验预览（`exp/v0.7.0-r5-preview` · `24U` · QEMU-0091 全套通过，等待实机验收）**
  - **Emulora 1.5 胶片色彩**：补齐双组 32 扇区 MIPU 2A 调色板发布/还原、10 款重拟合胶片配方与优化校准快捷键直切 UI；
  - **全 10 槽 NPU 纯 SD 热替 + 原生 `BH-02e`**：在保留 Slot 9 满血 5 层主体识别的同时开放原厂 0–8 槽（含 Slot 8 `744`）纯 SD 热切，内置安全回退与同眼去重；
  - **摄影师效率与无线体验**：原生 `d16/g17` 9 档网格解锁、电量 % / 焦距 HUD、长曝光透明清屏、自动拉起原厂 Wi-Fi 的免改 Linux 无线快传（BORROW）、`ZCFG` 40 B 原子防丢配置、无字库英文自回退与 2 KiB 流式音频。
- **后续研发方向（离线验证推进中，具体合入以实机闭环为准）**
  - **影像与视频能力扩展**：面向静态拍摄的进阶色彩/影调与连拍辅助能力，以及面向上手创作的视频辅助工具与规格扩展（当前均按严格隔离分支离线验证，待实机逐项确认安全后再合并）；
  - **对焦与跨模型生态**：更细粒度的主体识别与对焦策略调优，以及面向社区自定义模型的标准接口协作；
  - **面向未来 `v1.0` 正式版**：在多轮物理真机验证闭环的基础上，统一收口稳定性、交互体验与配套开发者诊断工具链。

---

## 五、致谢与社区生态

本项目站在 EXPEED 7 开源社区多位开拓者的肩膀上，特此致谢：

- **[WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra/tree/release/v1.0)** — 奠定 Card-Boot、ARM64 `EL0t` 沙箱、Portable WLM v2 与 `PolyForm-Noncommercial-1.0.0 + EXCEPTIONS.md` 许可生态；
- **[AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore)** — 无密钥 SAPLUGIN v6 刷写与一键 `revert` 基础设施；
- **[emf37/z5ii-qemu](https://github.com/emf37/z5ii-qemu)** — 让 Z5II `C 1.20` 完整冷启动、RTOS + Linux 与零补丁原生菜单离线回归成为可能；
- **[Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra)**、**[QHXWL/zf-mods](https://github.com/QHXWL/zf-mods)**、**[YCX81/z8-extended](https://github.com/YCX81/z8-extended)** 与 **[kaconAh/zr-airdrop](https://github.com/kaconAh/zr-airdrop)** — EXPEED 7 跨机型生态探索与架构互鉴；
- **[ye602a/FurryKON](https://github.com/ye602a/FurryKON)** — 作者独立维护的兽装主体识别 AF 固件与模型项目（与本底座解耦，各自按所属许可独立演进）；
- **FPW UIKIT (折纸千野)** — 本仓视觉文档与架构图沿用 FPW UIKit Obsidian 暗房美学规范。

---

## 六、许可（License）

本仓库独立原创部分与上游 [Fenestra release/v1.0](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 对齐，统一采用 **[PolyForm Noncommercial License 1.0.0](LICENSE)** 及 **[EXCEPTIONS.md](EXCEPTIONS.md)**（明确豁免商业摄影/影视拍摄与独立 `.wlm` 模块版权归属）。完整上游版权声明与外部依赖许可详见 **[NOTICE.md](NOTICE.md)**。
