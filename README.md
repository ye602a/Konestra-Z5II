<p align="center">
  <img src="docs/assets/konestra_hero_banner.png" alt="Konestra-Z5II — Lightweight Fenestra v1.0 Plugin Base & Dynamic Multi-WLM Runtime for Nikon Z5II" width="100%" />
</p>

<p align="center">
  <a href="#verified"><strong>实机验收</strong></a> ·
  <a href="#architecture"><strong>四层架构</strong></a> ·
  <a href="#quickstart"><strong>离线构建与验包</strong></a> ·
  <a href="docs/reproduce.md"><strong>QEMU 复现</strong></a> ·
  <a href="NOTICE.md"><strong>许可与致谢</strong></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Nikon_Z5II-C_1.20_Hardware_Verified-245943?style=flat-square&labelColor=17171A" alt="Nikon Z5II C 1.20 Hardware Verified" />
  <img src="https://img.shields.io/badge/SPI_NOR-4_Units_(37.2_KB)_Revertable-2C3E4A?style=flat-square&labelColor=17171A" alt="4 NOR Units Revertable" />
  <img src="https://img.shields.io/badge/Pool_1_Heap-0_B_Delta-E04426?style=flat-square&labelColor=17171A" alt="0 B Pool 1 Heap Delta" />
  <img src="https://img.shields.io/badge/Clean--Room-0_Vendor_Bytes-3F3F46?style=flat-square&labelColor=17171A" alt="Clean-Room 0 Vendor Bytes" />
  <img src="https://img.shields.io/badge/License-PolyForm_NC_1.0_%2B_Commercial_Photo-6B5B45?style=flat-square&labelColor=17171A" alt="PolyForm NC 1.0 + Commercial Photography" />
</p>

# Konestra-Z5II

**基于 [Fenestra v1.0](https://github.com/WonderLantern/Fenestra/tree/release/v1.0) 的 Nikon Z5II（`C 1.20`）轻量级卡载插件底座与动态多模块运行时。**

> [!WARNING]
> **早期首个公开预览版（`v0.1.0`）· 暂不建议普通机主直接上机刷写**
> 本次发布的 `v0.1.0` 是 `Konestra-Z5II` 的**第一个公开预览版**，核心定位是向社区公开干净的 Z5II `Fenestra v1.0` 移植架构、离线构建链与 QEMU 全链路复现方案，方便开发者审阅与共建。
> 虽然 4 单元动态多模块主链路已在作者个人 Z5II `C 1.20` 上完成实机验证，但项目仍处于**早期开发与快速演进阶段**——当前版本尚未包含机内安全格式化（Safe Format）、虚拟设置保护（Virtual NVM）与双卡槽支持，且尚未经过大范围多机身长周期实拍验证。**若你是日常拍摄机主，现阶段不建议直接刷机，建议先关注仓库，等待后续防呆机制与插件生态更完善后再考虑使用。**

> **为什么叫 Konestra？**
> `KON` 源于 Nikon 与作者独立维护的另一个开源对焦项目 [FurryKON](https://github.com/ye602a/FurryKON)，`nest` + **`Fenestra`** 意为基于 Fenestra v1.0 体系为 Z5II 打造一座安全、克制、标准的通用插件「巢/窗」。本项目与特定拍摄题材完全解耦——**面向所有 Nikon Z5II 摄影师**，且机身设定菜单保留上游统一的 **`Fenestra`** 入口以遵循社区跨机型使用习惯。

> **100% Clean-Room 声明**
> 本仓库**不含**任何 Nikon 专有固件字节、加密密钥、预编译 `.zplugin` 刷机包、AI 模型权重或设备序列号。所有面向相机的差分包均需由开发者在本地基于自己只读提取的 Z5II `C 1.20` 备份离线生成。刷写固件存在变砖风险，请务必保留完整原始备份并具备硬刷恢复能力。

---

<a id="verified"></a>

## 一、物理 Nikon Z5II `C 1.20` 实机验收现状（`v0.1.0` / `m2-dynamic`）

经过 `M1-Core (3U)` → `M1-Menu (4U)` → `M2.0` → **`M2.1-A (4 单元 m2-dynamic)`** 四轮分阶段物理真机递增验收，当前推荐配置 **`m2-dynamic`**（构建标签 `m1-df86770a`）已在实体 Nikon Z5II `C 1.20` 上完成主链路全线实测：

| 特性 / 指标 | `m2-dynamic` 实测结果（物理 Z5II `C 1.20`） | 说明 |
| :--- | :--- | :--- |
| **SPI NOR 侵入面** | 仅修改 **4 个 64 KiB 单元** `[31, 51, 128, 214]`（`.zplugin` 约 `37.2 KB`） | 仅 3 处 4 B 入口（`0x40339564` 扩展文本、`0x40803f68` PTP `0x94F0`、`0x40d63c94` 卡事件），**零 Format / 零 SPI NOR NVM 钩子**，支持 `ZFlashCore` 一键 `revert` 回纯净原厂 |
| **无卡 / `SAFE.FLG` 急停** | 双槽空卡与 Slot 1 `SAFE.FLG` 均秒级回退原厂，原厂菜单完整无损 | `FX10` 实测 `state=SKIPPED(2), gate=[ABORT], result=8/12`，2 秒内干净关机 |
| **精简 Core + 动态扫描** | `BOOT.BIN` 由 `347 KB` 裁剪至 **`98,568 B`**（49 导出），`P_D6280B.BIN` 约 **`49.3 KB`** | 自动扫描 `A:\FENESTRA\*.wlm` 与 `A:\FENESTRA\PLUGINS\*.wlm`（最多 8 模块），单模块故障/坏包仅隔离自身、不触发全局 `ABORT` |
| **真机三模块 EL0t 并发** | `hello.wlm` + `fk754.wlm` + 嵌套 `PLUGINS\demo.wlm` 同卡并发 **0 故障** | `seen=7 / prepared=7`；`fk754.wlm` 在真实 ARM64 `EL0t` 顶住 `1,580` 次硬件中断完成 `3,063` 次 SVC 往返（`VERIFIED_READONLY`） |
| **256 槽瘦身原生菜单** | 设定菜单首项直出 **`Fenestra`**（`arena_bytes = 191,054 B`，含 1% 精准电量与电池温度 HUD） | 原厂字符串池直读复用，相比早期全表拷贝原型节省 `>7 MiB` RAM；已收紧短标签（`Hello 88% 26C [EXT]`、`Pause #1101`）避免 Z5II 子菜单行宽裁切 |
| **实机内存水位（Pool 0 / 1）** | 3 模块并发后 Pool 0 尾部余量高达 **`8,238,192 B`（`7.86 MiB`）**，Pool 1 `Heap` 增量 **`0 B`** | 交互与热拔全程逐字节零漂移、零内存泄漏 |
| **热拔撤钩与安全关机** | LiveView 下物理热拔 Slot 1 经 `event 24` 即时置位 `ABORT`、`slim_menu_active=false`、`task_error=0` | 全程所有阶段拨动电源开关均在 **2 秒内干净关机** |
| **只读 PTP 诊断 (`FX10`)** | 独立 Windows WPD 工具 `host/fx10_diag.py` 读取 `0x94F0/'FX10'` 4,096 B 脱敏快照 | 奇偶 seqlock 一致性保护，所有原始内核/模块指针严格归零 `0x0` |

### 物理与仿真真实界面（Nikon Z5II `C 1.20` QEMU 原生 LCD 渲染）

<table>
  <tr>
    <td width="33.3%"><img src="docs/assets/qemu_01_setup_fenestra.png" alt="Z5II 设定菜单首项 Fenestra" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_02_fenestra_menu.png" alt="Fenestra 动态多模块菜单与短文案 HUD" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_03_hello_press2.png" alt="EL0t Hello 模块实时按键交互" width="100%" /></td>
  </tr>
  <tr>
    <td align="center"><sub><b>① 设定菜单首项接入</b><br>完整保留其余 51 项原厂设定</sub></td>
    <td align="center"><sub><b>② Fenestra 动态多模块页</b><br><code>Hello 0% 0C</code> + <code>Demo</code> + <code>Back</code></sub></td>
    <td align="center"><sub><b>③ EL0t 沙箱交互闭环</b><br><code>Press 2</code> 原生按键响应与持久化</sub></td>
  </tr>
</table>

### 明确限制与安全红线（使用前必读）

1. **仅限 Nikon Z5II `C 1.20`**：构建与打包器强制校验 BootLoader Units `0..13`、原厂 EG SHA-256（`d6280b26...6c44c`）及全部挂钩点 16 B / 64 B 函数前像；不匹配固件一律拒绝生成。
2. **仅支持 Slot 1（`A:`）exFAT 卡启动与 `SAFE.FLG` 检测**：`v0.1.0` 期间请保持 **Slot 2 留空**（双槽独立 ABI 将在后续 M2.2 推进）。
3. **切勿在装有 `FENESTRA/` 的卡上执行机内格式化**：`m2-dynamic` 刻意保持原厂格式化与原厂 SPI NOR 设置不变（无 Safe Format / Virtual NVM 拦截）；5 单元 `m2-base` 实验配置目前仍为 **`NO-GO`**，CLI 打包器已默认硬拦截。
4. **刷机工具注意**：通过 [AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore) 刷入生成的 `.zplugin` 时，请确认 `revertable=yes`；使用 `ZFlashCore 0.2.1` 时**切勿执行 `history purge`**。
5. **SD 侧小修免刷 NOR 说明**：`v0.1.0` 收紧了 `Demo` 行标签（`Play #N` / `Pause #N`）与 `HUD` 短文案（`Hello 88% 26C [EXT]`）以解决实机子菜单 18–20 字符右边界裁切，并保持 4 单元 NOR `m1-df86770a` 逐字节不变；已在真机刷过 `m1-df86770a` 的机主只需替换 SD 卡上的 `P_D6280B.BIN` 即可升级（外接 `EXT` 在短文案下的 PC 5V USB-C 实机显示待复核）。

---

<a id="architecture"></a>

## 二、四层轻量卡载架构

<p align="center">
  <img src="docs/assets/konestra_architecture.png" alt="Konestra-Z5II 4-Layer Card-Boot Runtime Architecture (FPW UIKit)" width="100%" />
</p>

| 目录 / 模块 | 说明 |
| :--- | :--- |
| **`port-z5ii/`** | Z5II `C 1.20` 静态 PTP/文本尾（`m1_static_tail.S`、`m1_fx10.c`）、动态目录加载与隔离（`port.c`、`m2_catalog.h`、`dynamic_policy.h`）、EL0t 会话（`session.c`、`m2_session.c`）、256 槽瘦身原生菜单（`m2_menu.c`、`z5_slim_menu_text.c`）与 1% 电量/温度服务（`z5_power_status.c`、`m2_sd.h`） |
| **`host/`** | 锁版本上游拉取（`fetch.py`）、交叉构建器（`build.py`、`m1_build.py`）、SAPLUGIN v6 离线打包与重放校验器（`build_m1_zplugin.py`）、独立 WPD `FX10` 诊断 CLI（`fx10_diag.py`） |
| **`targets/z5ii-c120.json`** | Z5II `C 1.20` 目标清单（80 函数、6 表、126 辅助地址、68 Port 字段，详见 [docs/template.md](docs/template.md) 与 [docs/coverage.md](docs/coverage.md)） |
| **`emulation/`** | 基于 `emf37/z5ii-qemu` 的无界面冷启动、原生菜单截图回归（Phase 5 `R106`）、`m2-dynamic` exFAT 与坏包隔离回归脚本（详见 [docs/native-menu.md](docs/native-menu.md)、[docs/design.md](docs/design.md)） |
| **`tests/`** | 双模式（`-B` / `-OB`）主机单元测试、Unicorn ARM64 指令校验与 GCC 13 ASan/UBSan C11 测试 |

---

<a id="quickstart"></a>

## 三、快速开始：离线构建、验包与只读诊断

### 1. 环境准备（WSL2 Ubuntu 24.04 x86_64）

需要 Python 3.12、Git、GCC 13、LLVM 21.1.8（`/usr/lib/llvm-21/bin`：`clang`、`ld.lld`、`llvm-objcopy`、`llvm-nm`、`llvm-readelf`、`llvm-size`）与 [requirements.txt](requirements.txt) 中的依赖（`capstone`、`unicorn` 等）。详细环境配置见 [docs/reproduce.md](docs/reproduce.md)。

```sh
export PYTHONDONTWRITEBYTECODE=1
export PATH=/usr/lib/llvm-21/bin:$PATH
python3 -B host/fetch.py --fetch --all
```

### 2. 构建推荐的 4 单元 `m2-dynamic`（含 Core、Port、内置示例 `.wlm` 与 `.zplugin`）

设 `$P0` 指向你从自己 Z5II `C 1.20` 只读备份的 `134,217,728 B` 完整 NOR 镜像（可选传入 `--fk754 <fk754.wlm>` 绑定外部只读验证模块）：

```sh
# 1) 构建 4 单元 m2-dynamic（输出至被 Git 忽略的 build/m2-dynamic/）
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m2-dynamic --out build/m2-dynamic

# 2) 生成并自回放校验 4 单元 SAPLUGIN v6（强制验证 [31, 51, 128, 214] 与 0 原样字面量）
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile m2-dynamic \
  --build build/m2-dynamic \
  --out build/m2-dynamic/konestra-z5ii-m2-dynamic-c120.zplugin
```

将 `build/m2-dynamic/FENESTRA/`（包含 **`98,568 B` `BOOT.BIN`**、**`PORTS/P_D6280B.BIN`**、`hello.wlm` 及可选 `PLUGINS/demo.wlm` 等）拷贝到 **Slot 1 exFAT 存储卡**根目录。首次上机前请务必按 `无卡开机 → 卡根放 SAFE.FLG 急停 → 删 SAFE.FLG 启动` 三步渐进验证。

### 3. 运行离线单测、ASan/UBSan 与洁净室审计

```sh
# 洁净室与许可合规审计（无需任何私有输入）
python3 -B tools/audit_cleanroom.py

# 全套主机单测与 GCC ASan/UBSan（传入 Z5II_P0 时额外核验全部 C 1.20 前像）
python3 -B -m unittest discover -s tests -p 'test_*.py'
python3 -OB -m unittest discover -s tests -p 'test_*.py'

# FX10 诊断协议离线自检（Windows 联机时传入 --bridge-exe 指向 Z5iiPtpBridge.exe）
python3 -B host/fx10_diag.py --demo
```

---

## 四、开发路线图与共建倡议

`Konestra-Z5II` 的核心目标是在 **尽量克制的 NOR 改动与可一键 `revert` 回滚** 的前提下，为 Nikon Z5II（`C 1.20`）打磨一座安全、稳定、兼容上游 [Fenestra v1.0](https://github.com/WonderLantern/Fenestra/tree/release/v1.0) 生态的通用插件底座，再在此之上以模块化方式逐步丰富摄影师常用的实用功能。

> 为保证安全透明，下文严格区分 **已物理真机验证**、**已完成仿真待真机验收** 与 **规划探索** 三类状态。欢迎在置顶共建贴 **[#1 欢迎一起建设 Nikon Z5II 的 Fenestra 开放插件生态](https://github.com/ye602a/Konestra-Z5II/issues/1)** 认领方向、交流想法或分享你的拍摄需求！

- **已完成并真机验收（`v0.1.0` · 当前公开分支）**
  - 4 单元 `m2-dynamic` 动态多模块底座：256 槽瘦身原生菜单、`PLUGINS/` 动态加载、单模块故障隔离、1% 电量/温度 HUD、热拔卡实时撤防与 `FX10` 脱敏诊断。
- **已完成离线与 QEMU 回归，待实机验证后合入（`v0.2.0` 候选）**
  - **完整 7 单元安全底座（`M2.2`）**：机内安全格式化（Safe Format）、可选 10 块虚拟设置保护（Virtual NVM）、双卡槽 `A:/B:` 支持、29 语言解锁与纯内存图标宿主。
  - **上游便携 `.wlm` 兼容与工具链（`M3 / M3.1` · 纯 SD 升级，0 新增 NOR）**：对齐上游 `--portable`（`0x370000`）标准服务（沙箱私有文件、兼容电源查询、受控内存/消息/定时器）、放宽单包至 `256 KiB`、独立电源状态行与对话框交互，以及零依赖离线卡管理工具 `konestra_card_tool.py`。
- **近期推进中（`M3.2` · 纯 SD 方向）**
  - 原生菜单页图形场景渲染（CLEAR / RECT / 字形绘制）与 LiveView 前景叠加层的可逆可行性验证；
  - 将常用开关逐步收拢至机内菜单，减少手动维护 SD 标志文件，并同步对齐纯净上游 `emf37/z5ii-qemu`（PR #2/#3/#4）复现流程。
- **中期规划（`M4`）**
  - **通用主体识别与对焦扩展承载**：在 7 单元底座真机稳定后，探索以低侵入单底座方式承载 `FurryKON` 及社区通用的 `camera.subjects` 主体扩展接口，方便机主在原厂与自定义识别主体间安全切换。
- **中长期实用插件与生态探索（`M5`）**
  - 优先面向日常与静照外拍场景，按模块化思路逐步探索并验证：自定义电子快门音、取景辅助线/实时 OSD、RAW 预拍、监看/照片色彩辅助以及更完整的 WLM 原生模块能力。
  - 所有新能力均以“不破坏原厂回退路径、先过离线仿真与红队审计、再做实机验收”为前提；欢迎社区开发者通过 **[Issue #1](https://github.com/ye602a/Konestra-Z5II/issues/1)** 或 PR 共同讨论和贡献便携 `.wlm` 插件。

---

## 五、致谢与社区生态

本项目站在 EXPEED 7 开源社区多位开拓者的肩膀上，特此致谢：

- **[WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra/tree/release/v1.0)** — 奠定 Card-Boot、ARM64 `EL0t` 沙箱、Portable WLM v2 与 `PolyForm-Noncommercial-1.0.0 + EXCEPTIONS.md` 许可生态；
- **[AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore)** — 无密钥 SAPLUGIN v6 刷写与一键 `revert` 基础设施；
- **[emf37/z5ii-qemu](https://github.com/emf37/z5ii-qemu)** — 让 Z5II `C 1.20` 完整冷启动、RTOS + Linux 与原生菜单离线回归成为可能；
- **[Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra)** 与 **[YCX81/fenestra-z8](https://github.com/YCX81/fenestra-z8)** — EXPEED 7 跨机型工程参考；
- **[ye602a/FurryKON](https://github.com/ye602a/FurryKON)** — 作者独立维护的兽装主体识别 AF 固件与模型项目（与本底座解耦，各自按所属许可独立演进）；
- **FPW UIKIT (折纸千野)** — 本仓视觉文档与架构图沿用 FPW UIKit Obsidian 暗房美学规范。

---

## 六、许可（License）

本仓库独立原创部分与上游 [Fenestra release/v1.0](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 对齐，统一采用 **[PolyForm Noncommercial License 1.0.0](LICENSE)** 及 **[EXCEPTIONS.md](EXCEPTIONS.md)**（明确豁免商业摄影/影视拍摄与独立 `.wlm` 模块版权归属）。完整上游版权声明与外部依赖许可详见 **[NOTICE.md](NOTICE.md)**。
