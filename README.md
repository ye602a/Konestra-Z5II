<p align="center">
  <img src="docs/assets/konestra_hero_banner.png" alt="Konestra-Z5II — Lightweight Fenestra v1.0 Plugin Base & Portable WLM Runtime for Nikon Z5II" width="100%" />
</p>

<p align="center">
  <a href="#verified"><strong>实机验收</strong></a> ·
  <a href="#architecture"><strong>架构与模块</strong></a> ·
  <a href="#quickstart"><strong>构建与卡工具</strong></a> ·
  <a href="docs/reproduce.md"><strong>上游 QEMU 复现</strong></a> ·
  <a href="NOTICE.md"><strong>许可与致谢</strong></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Nikon_Z5II-C_1.20_Hardware_Verified-245943?style=flat-square&labelColor=17171A" alt="Nikon Z5II C 1.20 Hardware Verified" />
  <img src="https://img.shields.io/badge/SPI_NOR-7U_Base_%7C_9U_Single_Base-2C3E4A?style=flat-square&labelColor=17171A" alt="7U Base or 9U Single Base Revertable" />
  <img src="https://img.shields.io/badge/Pure_SD_Diet-%2B203_KiB_Pool_0_HW-E04426?style=flat-square&labelColor=17171A" alt="+203 KiB Pool 0 Hardware Verified" />
  <img src="https://img.shields.io/badge/Clean--Room-0_Vendor_Bytes-3F3F46?style=flat-square&labelColor=17171A" alt="Clean-Room 0 Vendor Bytes" />
  <img src="https://img.shields.io/badge/License-PolyForm_NC_1.0_%2B_Commercial_Photo-6B5B45?style=flat-square&labelColor=17171A" alt="PolyForm NC 1.0 + Commercial Photography" />
</p>

# Konestra-Z5II

**基于 [Fenestra v1.0](https://github.com/WonderLantern/Fenestra/tree/release/v1.0) 的 Nikon Z5II（`C 1.20`）轻量级卡载插件底座、安全格式化/虚拟设置保护、社区便携 WLM 运行时与单底座 754 模型热切承载。**

> [!WARNING]
> **早期公开预览版（`v0.3.0`）· 面向开发者与进阶玩家，日常主力机主仍建议观望**
> `v0.3.0` 在保留 7 单元 `m2-full`（RC2.1）与 4 单元 `m2-dynamic` 逐字节兼容的前提下，完成了两项物理 **Nikon Z5II `C 1.20`** 实机里程碑：① **9 单元单底座 `m4-furrykon`**（在 7 单元底座上仅增 2 单元 `[29, 201]`，实机 `52/52` 通过标准 Fenestra 插件与 1.54 MB 同骨架主体模型热切/Safe Format/带电热拔自动回滚共存）；② **零新增 NOR 纯 SD 内存瘦身（实机 `Pool 0` 净增 `+203 KiB`）+ 简体中文原生菜单修复 + `module.memory v1`**（实机 `38/38` 通过，物理后屏 LCD 与 EVF OpenVG 渲染均已实测）。
> 但项目仍处于快速演进期——目前仅在作者个人单台 Z5II `C 1.20` 上完成实机验收，尚未经过多机身长周期实拍考验。**日常干活或单机主力用户仍建议先观望或在纯净上游 QEMU 模拟器中体验。**

> **为什么叫 Konestra？**
> 名称取自目标机身品牌 **Nikon** 的尾音 `KON`（同时呼应作者个人独立维护的开源对焦项目 [FurryKON](https://github.com/ye602a/FurryKON)），加上 `nest` 与 **`Fenestra`**，意为基于 Fenestra v1.0 体系为 Z5II 打造一座安全、克制、标准的通用插件「巢/窗」。**本项目为社区第三方非官方独立开源项目，与 Nikon / RED 没有任何官方合作、关联或背书**；且与特定拍摄题材完全解耦——**面向所有 Nikon Z5II 摄影师**，机身设定菜单保留上游统一的 **`Fenestra`** 入口以遵循社区跨机型使用习惯。

> **100% Clean-Room 声明**
> 本仓库**不含**任何 Nikon 专有固件字节、加密密钥、预编译 `.zplugin` 刷机包、AI 模型权重或设备序列号。所有面向相机的差分包均需由开发者在本地基于自己只读提取的 Z5II `C 1.20` 备份离线生成。刷写固件存在变砖风险，请务必保留完整原始备份并具备硬刷恢复能力。

---

<a id="verified"></a>

## 一、物理 Nikon Z5II `C 1.20` 实机验收现状（`v0.3.0`：`m2-full` / `m3-sd` / `m4-furrykon`）

在 `v0.1.0`（4 单元 `m2-dynamic`）与 `v0.2.0`（7 单元 `m2-full` RC2.1 + 零新增 NOR `m3-sd`）的基础上，`v0.3.0` 进一步完成了 **9 单元单底座（`m4-furrykon`）** 与 **零新增 NOR 纯 SD 内存瘦身（`-212 KiB` 结构减负 / 实机 `Pool 0` 实增 `+203 KiB`）+ 简体中文原生菜单修复** 的物理真机全闭环（4 单元与 7 单元旧配置仍全部保留且冷构建逐字节可复现）：

| 特性 / 指标 | `v0.3.0` 实测结果（物理 Nikon Z5II `C 1.20`） | 说明 |
| :--- | :--- | :--- |
| **9 单元单底座（`m4-furrykon`）** | 精准修改 **9 个 64 KiB 单元** `[29, 31, 46, 47, 51, 128, 201, 214, 215]`（`.zplugin` 约 `270 KB`，`m1-9076f597`，`revertable=yes`） | 在 7 单元底座上仅增 `[29, 201]`，同一套底座共存标准 Fenestra 插件与 1.54 MB 同骨架 AI 主体模型热切（`PCNNP 754`：`2.0 ms` 拷贝 / `99.9 ms` 闭门 / 活体 AF-C 4,592 帧零丢失 / 带电热拔 `123.8–129.2 ms` 自动回滚原厂 ROM `0xA00B1350`，累计 `9,711 == 9,711` 帧 `OBSERVER_GAP=0`） |
| **7 单元安全底座（`m2-full` RC2.1）** | 仅修改 **7 个 64 KiB 单元** `[31, 46, 47, 51, 128, 214, 215]`（`.zplugin` 约 `57.2 KB`，`m1-0123afdb`） | 如无需主体模型热切，可继续选择最轻的 7 单元底座；后续纯 SD 升级均**新增 NOR 单元 = 0** |
| **纯 SD 内存瘦身（`v0.3.0` 配对双 BIN）** | 裁掉 `BOOT.BIN` 4 个休眠通信子对象（`-166.8 KiB`）+ 动态 Worker 表（`-41.4 KiB`）；物理 Z5II 同等 Demo / Safe Format 态实测 **`Pool 0 = 8,982,480 B`**（相对旧版 `8,774,608 B` 实增 **`+207,872 B / +203.00 KiB`**） | 全程最低水位 `8,570,688 B`（`8.17 MiB`），Pool 1 `Heap` 增量 `0 B`；新增 `module.memory v1` 单锁全池 `(total, largest, tail)` 查询。**`BOOT.BIN` 与 `P_D6280B.BIN` 须成对升级** |
| **简体中文原生菜单修复与配额提升** | 新增 UTF-8 → UTF-16LE（BMP）原生菜单映射，物理 Z5II 简体中文界面 `Fenestra` 菜单与 `Settings` 清晰无乱码 | 单 `.wlm` 包上限提升至 **`1 MiB`**，沙箱私有文件写配额提升至 **`8 MiB`**（带 `seek64`） |
| **机内安全格式化（Safe Format v2）** | 7 单元连续 **2 次**与 9 单元 `754 Active` 共存态机内格式化均零报错、零撤防（`gate=42`、`format_calls=1..2`、`rc=0`、`step=9`） | 读卡器实证 `DCIM\` 100% 清空，同时 `FENESTRA\`、`FWEXT\` 与 `FURRYKON\` 毫发无损，格式化期间 `V3.3C` 热切模型不掉线且 Pool 0 零泄漏 |
| **可选虚拟设置保护（Virtual NVM）** | 默认关闭，通过机内 `Settings` 或 `VNVM.ON` 启用；7 单元实机关机落盘 **7 块 × A/B 双代共 14/14 文件 CRC32 全过** | 实机验证修改显示屏亮度 `0 → +1` 与忙菜单自动回读恢复；低内存或 9 单元满载时自动安全拒开、保留 `Safe Format` |
| **双卡槽 `A:/B:`、29 语言与便携 WLM** | 支持副卡热插拔零干扰、单卡 Slot 2 (`B:`) 启动、机背 **29 种语言解锁**，以及未改字节的上游 `--portable (0x370000)` `wl_hello` / `wl_demo` | 完整提供 `camera.card.files`、`camera.power.status`、`module.memory`、`FX_UI_DIALOG` 与受控核心服务 |
| **物理后屏 LCD 与 EVF 实时 OpenVG** | 物理 Z5II **后屏 LCD（`1/1/2`）与物理 EVF（`1/4/2`）** 均实机通过上游 `wl_demo` 黑底绿字 Matrix 字符雨渲染 | 100% 经原厂 `APPMENU` 线程（通知 `634` + 原子信箱）提交与合成；播放中按 `←` / `MENU` 即时退出零花屏；底栏纯电池灭 `EXT`、直连 USB-PD 充电宝亮 `EXT` |

### 物理与纯净上游 QEMU 真实界面（Nikon Z5II `C 1.20`）

<table>
  <tr>
    <td width="33.3%"><img src="docs/assets/qemu_01_setup_fenestra.png" alt="Z5II 设定菜单首项 Fenestra" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_04_settings_active.png" alt="机内 Settings 实时状态与安全开关" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_05_demo_matrix_rain.png" alt="上游未改字节 wl_demo 实时 OpenVG 绿字字符雨" width="100%" /></td>
  </tr>
  <tr>
    <td align="center"><sub><b>① 设定菜单首项接入</b><br>保留全部 51 项原厂设定，解锁 29 语言</sub></td>
    <td align="center"><sub><b>② 机内 Settings 开关页</b><br><code>Safe Format</code> / <code>Virtual NVM</code> / <code>Safe Mode</code></sub></td>
    <td align="center"><sub><b>③ 上游原包 OpenVG 字符雨</b><br>纯净上游 QEMU 与物理 Z5II 后屏均已实证</sub></td>
  </tr>
</table>

### 明确边界与安全红线（使用前必读）

1. **仅限 Nikon Z5II `C 1.20`**：构建与打包器强制校验 BootLoader Units `0..13`、原厂 EG SHA-256（`d6280b26...6c44c`）及全部挂钩点 16 B / 64 B 函数前像；不匹配固件一律拒绝生成。
2. **显示、模型与供电实机覆盖边界**：
   - `m3-sd` / `m4-furrykon` OpenVG 菜单场景已在物理 Z5II **后屏 LCD（`1/1/2`）与物理 EVF（`1/4/2`）** 实测通过；外接 **HDMI（`1/2/2`）** 路由目前依据固件反汇编推断，尚未实机抽检。
   - 9 单元 `m4-furrykon` 承载通用的 1.54 MB 同骨架 `PCNNP 754` 热切与自动回滚（不内置 FurryKON 专有的 `BH-02d` 眼部后处理、`RANK754` 或狼头图标；完整叠加层属于下一阶段 `M5` / `v0.4.0`）。
   - 外接供电指示 `EXT` 已实机验证纯电池（灭）、普通 PC 5V USB-C（灭，机身仍走电池模式 `S=1`）与 USB-PD 充电宝（亮）；原厂 AC 假电池与竖拍手柄尚未实机抽检。
3. **成对升级与 `Virtual NVM` 内存门禁**：`v0.3.0` 精简了 Core 运行态结构体与动态 Worker 表，升级 SD 卡时**必须成对替换 `FENESTRA/BOOT.BIN` 与 `FENESTRA/PORTS/P_D6280B.BIN`**，不可混用旧版。`Virtual NVM` 默认关闭，当同时加载多模块导致 Pool 0 余量低于准入线时自动拒开并保留 `Safe Format`。
4. **刷机、回退与紧急救砖铁律**：通过 [AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore) 刷入生成的 `.zplugin` 时，请使用 **Slot 2（卡槽 2）+ MBR 分区 + FAT32 + 根目录唯一 `SAPPLED.BIN`**，确认 `revertable=yes`；使用官方 `ZFlashCore 0.2.1` 时**切勿执行 `history purge`**（上游修复见 PR #2）。**紧急救砖提示**：如因异常写入导致拨电源 `ON` 无响应，请将电源开关保持 **`OFF`** → 插好 **Slot 2** 救援卡 → **先按住「监视器模式键 M（取景器左小键）+ AF-ON + 快门全按」再装入电池**保持数秒，即可直接唤醒 SAPP 恢复原厂备份。

---

<a id="architecture"></a>

## 二、架构与核心模块

<p align="center">
  <img src="docs/assets/konestra_architecture.png" alt="Konestra-Z5II 4-Layer Card-Boot Runtime Architecture (FPW UIKit)" width="100%" />
</p>

| 目录 / 模块 | 说明 |
| :--- | :--- |
| **`port-z5ii/`（7 单元安全底座）** | 静态尾与脱敏诊断（`m1_static_tail.S`、`m1_fx10.c`）、完整运行时协同（`m2_full.c`、`m2_guard_v2.c`）、Safe Format v2 与 10 块 A/B 双代 Virtual NVM（`z5_safe_format_vnvm_v2.c`）、双卡槽 `A:/B:`（`z5_dual_slot.c`）、29 语言解锁（`z5_lang_unlock.c`）与纯内存图标宿主（`z5_icon_host.c`、`z5_icon_override.c`） |
| **`port-z5ii/`（纯 SD `m3-sd` 扩展）** | 社区便携 `0x370000` 服务（`m3_services.c`）、沙箱私有文件 + `seek64` + 配额（`m3_private_files.c`）、兼容电源状态服务（`m3_power_status_compat.c`、`z5_power_status.c`）、`APPMENU` 通知 `634` 线程安全 OpenVG 场景绘制（`m3_display.c`、`m3_scene_mailbox.h`）与机内 `Settings` 菜单（`m2_menu.c`） |
| **`host/`** | 锁版本上游拉取（`fetch.py`）、全配置构建器（`build.py`、`m1_build.py`、`m2_sites.py`）、SAPLUGIN v6 离线打包与回放校验器（`build_m1_zplugin.py`）、零依赖 SD 卡准备/检查/VNVM 校验/JSON 诊断工具（`konestra_card_tool.py`）与 Windows WPD `FX10` 诊断 CLI（`fx10_diag.py`） |
| **`targets/z5ii-c120.json`** | Z5II `C 1.20` 目标清单（80 函数、6 表、126 辅助地址、68 Port 字段，详见 [docs/template.md](docs/template.md) 与 [docs/coverage.md](docs/coverage.md)） |
| **`emulation/`** | 基于纯净上游 `emf37/z5ii-qemu` 的无界面冷启动、原生菜单、Safe Format / VNVM、上游原包 `wl_demo` 像素验真、播放中断压测与三启机内开关回归脚本（`m2_base.py`、`scene_proof.py`、`menu_settings.py`） |
| **`tests/`** | 双模式（`-B` / `-OB`）主机单元测试、Unicorn ARM64 指令校验与 GCC 13 ASan/UBSan/LSan C11 测试 |

---

<a id="quickstart"></a>

## 三、快速开始：离线构建、卡工具与只读诊断

### 1. 环境准备（WSL2 Ubuntu 24.04 x86_64）

需要 Python 3.12、Git、GCC 13、LLVM 21.1.8（`/usr/lib/llvm-21/bin`：`clang`、`ld.lld`、`llvm-objcopy`、`llvm-nm`、`llvm-readelf`、`llvm-size`）与 [requirements.txt](requirements.txt) 中的依赖（`capstone`、`unicorn` 等）。详细环境与纯净上游 `emf37/z5ii-qemu` 复现步骤见 [docs/reproduce.md](docs/reproduce.md)。

```sh
export PYTHONDONTWRITEBYTECODE=1
export PATH=/usr/lib/llvm-21/bin:$PATH
python3 -B host/fetch.py --fetch --all
```

### 2. 构建推荐的 `v0.3.0` 配置（7 单元通用底座 或 9 单元单底座）

设 `$P0` 指向你从自己 Z5II `C 1.20` 只读备份的 `134,217,728 B` 完整 NOR 镜像：

```sh
# 方案 A：7 单元 m2-full (RC2.1) + 零新增 NOR 的纯 SD m3-sd（-212 KiB 瘦身 + CJK 菜单）
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m2-full --out build/m2-full
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile m2-full \
  --build build/m2-full \
  --out build/m2-full/konestra-z5ii-m2-full-c120.zplugin
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m3-sd --out build/m3-sd

# 方案 B：9 单元单底座 m4-furrykon（共存 Fenestra 插件与 1.54 MB 同骨架 754 主体模型热切）
# 需传入双许可的 FurryKON z5ii/sd_loader 目录路径（详见 NOTICE.md）
FK_SD_LOADER="$FK_LOADER" python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m4-furrykon --out build/m4-furrykon
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile m4-furrykon \
  --build build/m4-furrykon \
  --out build/m4-furrykon/konestra-z5ii-m4-furrykon-c120.zplugin
```

*(升级纯 SD 运行时时，请务必将构建产出的 `FENESTRA/BOOT.BIN` 与 `FENESTRA/PORTS/P_D6280B.BIN` **成对**替换到 SD 卡上；如需最小侵入的 4 单元动态底座，仍可将 `--m1-profile` / `--profile` 替换为 `m2-dynamic`。)*

### 3. 零依赖 SD 卡管理与离线诊断工具（`konestra_card_tool.py`）

`host/konestra_card_tool.py` 仅依赖 Python 标准库（Windows / WSL / Linux / macOS 通用），用于一键准备卡目录、校验 `VNVM` 双代 CRC32 及解析 `FX10` 诊断快照：

```sh
# 准备 SD 卡布局（支持 --enable-vnvm / --safe-flag / --plugin <*.wlm>）
python3 -B host/konestra_card_tool.py prepare-card --build build/m3-sd --card <CARD_ROOT>

# 检查卡上 FENESTRA/ 布局、标志位与插件清单
python3 -B host/konestra_card_tool.py inspect-card --card <CARD_ROOT>

# 校验 FENESTRA/NVM/D6280B/ 全部 A/B 双代块头与 CRC32
python3 -B host/konestra_card_tool.py verify-nvm --card <CARD_ROOT>

# 对 fx10_diag.py --full 采集的 JSON 执行自动化健康诊断（通过返回 RC=0）
python3 -B host/konestra_card_tool.py diagnose-json --profile m3-sd <fx10_snapshot.json>
```

首次上机前，请始终遵循 `无卡开机确认原厂完整 → 放 SAFE.FLG 确认急停 → 删 SAFE.FLG 正常进入 Fenestra` 三步渐进验证。

### 4. 运行离线单测与洁净室审计

```sh
# 洁净室与许可合规审计（无需任何私有输入）
python3 -B tools/audit_cleanroom.py

# 全套主机单测（传入 Z5II_P0 时额外核验全部 C 1.20 固件前像）
python3 -B -m unittest discover -s tests -p 'test_*.py'
python3 -OB -m unittest discover -s tests -p 'test_*.py'

# FX10 诊断协议离线自检（Windows 联机时传入 --bridge-exe 指向 Z5iiPtpBridge.exe）
python3 -B host/fx10_diag.py --demo
```

---

## 四、开发路线图与共建倡议

`Konestra-Z5II` 的核心目标是在 **尽量克制的 NOR 改动与可一键 `revert` 回滚** 的前提下，为 Nikon Z5II（`C 1.20`）打磨一座安全、稳定、兼容上游 [Fenestra v1.0](https://github.com/WonderLantern/Fenestra/tree/release/v1.0) 生态的通用插件底座，再在此之上以模块化方式逐步丰富摄影师常用的实用功能。

> 为保证安全透明，下文严格区分 **已物理真机验证**、**推进中/离线原型** 与 **规划探索** 三类状态。欢迎在置顶共建贴 **[#1 欢迎一起建设 Nikon Z5II 的 Fenestra 开放插件生态](https://github.com/ye602a/Konestra-Z5II/issues/1)** 认领方向、交流想法或分享你的拍摄需求！

- **已完成并物理真机验收（`v0.1.0` → `v0.3.0`）**
  - **4 单元 `m2-dynamic`（`v0.1.0`）**：256 槽瘦身原生菜单、`PLUGINS/` 动态加载、单模块故障隔离、热拔卡实时撤防与 `FX10` 脱敏诊断。
  - **7 单元 `m2-full` RC2.1 + `m3-sd`（`v0.2.0`）**：Safe Format v2 连续格式化保护、可选 10 块 A/B 双代 Virtual NVM、双卡槽 `A:/B:`、29 语言解锁、上游 `--portable`（`0x370000`）WLM 兼容、后屏 LCD 与物理 EVF 实时 OpenVG 渲染、机内 `Settings` 开关与精准供电 HUD。
  - **9 单元单底座 `m4-furrykon` + 纯 SD 内存瘦身与中文修复（`v0.3.0`）**：标准 Fenestra 插件与 1.54 MB 同骨架 754 模型热切/Safe Format/带电热拔自动回滚物理真机 `52/52` 全通；纯 SD 双 BIN 瘦身实机 `Pool 0` 净增 `+203 KiB`、`module.memory v1` 单锁全池查询、UTF-8→UTF-16LE 简体中文原生菜单修复、1 MiB 包上限与 8 MiB 写配额实机 `38/38` 全通。
- **近期推进中（`v0.4.0` / `M5-A` 阶段）**
  - **12 单元完整主体识别叠加层（`M5-A` Stage 1 已物理真机全通）**：在 9 单元基础上仅增 3 个 AF 单元，已在物理 Z5II `C 1.20` 实机跑通 1 轮 + 5 连轮 **6 步 `BA2` 安全冷重载**（停机 `1.04–1.07 ms`、握手等待 `14.1–16.6 ms`、零泄漏零故障）；Stage 2 完整自定义模型 + 4 狼头实机闭环验收中；
  - **单卡多主体 `.ZSP`（KSP1）切换**：离线与 23 场 `P0+LI` QEMU 已通过（+0 NOR），并与跨机型 EXPEED 7 Subject Service RFC（`YCX81/z8-extended#13`）保持接口对齐；
  - **面向摄影师的伴侣工具（`Konestra × FPW Tool`）**：原生 Windows 单文件桌面伴侣（免装驱动只读体检、AI 主体切换、64 槽 `.NP3` 胶片配方库、写卡 SHA-256 回读留证与 SAPP 防呆）持续打磨中。
- **下一代架构与实用插件探索（`v0.5.0` 精简路线）**
  - **极简 Release 底座**：计划将 Release 与 Dev 物理分层（Release 剥离静态无卡 PTP 与重型全盘 VNVM，改用轻量 `.CFG` 释放 `~505 KiB Pool 0`、探索极简 2U NOR + 运行时受控路由，`.ZSP` 凭同骨架守卫实现免白名单即拷即用）；
  - 围绕普通 Z5II 摄影师的实用痛点，以模块化方式探索原厂风格 ON/OFF 滑块与 `?` 帮助、d16/g17 参考线全解锁、竖拍视频方向（`tkhd`）、500 ms 长自定义 WAV 快门音、以及面向单拍慢拍的零 Pool 0 增长物理胶片后处理（如 Emulora 光谱显色 + 颗粒/眩光）；欢迎通过 **[Issue #1](https://github.com/ye602a/Konestra-Z5II/issues/1)** 或 PR 一起共建。

---

## 五、致谢与社区生态

本项目站在 EXPEED 7 开源社区多位开拓者的肩膀上，特此致谢：

- **[WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra/tree/release/v1.0)** — 奠定 Card-Boot、ARM64 `EL0t` 沙箱、Portable WLM v2 与 `PolyForm-Noncommercial-1.0.0 + EXCEPTIONS.md` 许可生态；
- **[AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore)** — 无密钥 SAPLUGIN v6 刷写与一键 `revert` 基础设施；
- **[emf37/z5ii-qemu](https://github.com/emf37/z5ii-qemu)** — 让 Z5II `C 1.20` 完整冷启动、RTOS + Linux 与零补丁原生菜单离线回归成为可能；
- **[Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra)** 与 **[YCX81/fenestra-z8](https://github.com/YCX81/fenestra-z8)** — EXPEED 7 跨机型工程参考；
- **[ye602a/FurryKON](https://github.com/ye602a/FurryKON)** — 作者独立维护的兽装主体识别 AF 固件与模型项目（与本底座解耦，各自按所属许可独立演进）；
- **FPW UIKIT (折纸千野)** — 本仓视觉文档与架构图沿用 FPW UIKit Obsidian 暗房美学规范。

---

## 六、许可（License）

本仓库独立原创部分与上游 [Fenestra release/v1.0](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 对齐，统一采用 **[PolyForm Noncommercial License 1.0.0](LICENSE)** 及 **[EXCEPTIONS.md](EXCEPTIONS.md)**（明确豁免商业摄影/影视拍摄与独立 `.wlm` 模块版权归属）。完整上游版权声明与外部依赖许可详见 **[NOTICE.md](NOTICE.md)**。
