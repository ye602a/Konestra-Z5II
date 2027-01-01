<p align="center">
  <img src="docs/assets/konestra_hero_banner.png" alt="Konestra-Z5II — Nikon Z5II 开源扩展底座与摄影师工具集" width="100%" />
</p>

<p align="center">
  <a href="ROADMAP.md"><strong>产品路线图</strong></a> ·
  <a href="#features"><strong>核心特性</strong></a> ·
  <a href="#roadmap"><strong>演进概览</strong></a> ·
  <a href="#quickstart"><strong>离线构建</strong></a> ·
  <a href="#safety"><strong>安全与救砖</strong></a> ·
  <a href="https://github.com/ye602a/Konestra-Z5II/discussions/2"><strong>讨论区</strong></a> ·
  <a href="NOTICE.md"><strong>许可与致谢</strong></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Release-v0.5.0--beta.1_Pre--release-D97706?style=flat-square&labelColor=17171A" alt="v0.5.0-beta.1 Pre-release" />
  <img src="https://img.shields.io/badge/Target-Nikon_Z5II_(C_1.20)-245943?style=flat-square&labelColor=17171A" alt="Nikon Z5II C 1.20" />
  <img src="https://img.shields.io/badge/Clean--Room-0_Vendor_Bytes-3F3F46?style=flat-square&labelColor=17171A" alt="Clean-Room 0 Vendor Bytes" />
  <img src="https://img.shields.io/badge/License-PolyForm_NC_1.0_%2B_Commercial_Photo-6B5B45?style=flat-square&labelColor=17171A" alt="PolyForm NC 1.0 + Commercial Photography" />
</p>

# Konestra-Z5II

**面向 Nikon Z5II（`C 1.20`）的开源扩展底座与摄影师工具集。**

基于 [Fenestra v1.0](https://github.com/WonderLantern/Fenestra/tree/release/v1.0) 卡载运行期体系构建，全面沿用尼康原生菜单与操控逻辑，插卡启用、拔卡即回原厂。本项目为独立非官方开源项目，与 Nikon / RED 无任何官方关联。

> [!WARNING]
> **公开测试预览版（Pre-release）与 Clean-Room 声明**  
> 当前版本面向开发者与具备硬刷恢复能力的进阶用户测试与反馈，尚未经过多机身、长周期商业高强度验证，**日常主力商用拍摄请暂勿刷入**。  
> 本仓库**不含**任何厂商固件字节、加密密钥、预编译刷机包或 AI 模型权重；所有差分包均需由开发者基于自己只读提取的 Z5II `C 1.20` 备份在本地离线生成。

> [!TIP]
> **分支与版本指引**  
> - **`main`（当前分支 · `v0.5.0-beta.1`）**：已完成物理 Z5II 实机验证的稳定参照基线。  
> - **[`exp/v0.7.0-r5-preview`](https://github.com/ye602a/Konestra-Z5II/tree/exp/v0.7.0-r5-preview)**：最新公开实验预览分支，整合了 Emulora 胶片显影增强、原厂 9 档构图网格、取景电量/焦距提示、无线快传与多槽 AI 主体热载等进阶能力（已完成离线仿真回归，**仍待实机验收与社区反馈**）。

---

<a id="features"></a>

## 核心特性

| 模块 | 当前能力与亮点 | 状态 |
| :--- | :--- | :---: |
| **轻量卡载底座** | 固定跳板加载、插卡运行与拔卡回原厂、低电量写卡保护、Safe Format 防误格、一键安全模式 | 已实机验证 |
| **基础操控增强** | 29 国系统语言完整解锁、全局 PC 英文 QWERTY 键盘、隐藏冗余创意优化校准、竖拍视频方向标记、原生双语菜单 | 已实机验证 |
| **[Emulora](https://github.com/ye602a/emulora) 物理胶片模拟** | 基于 SpektraFilm 体系，由 Emulora 桌面端经 81 波长全光谱建模离线解算胶片色彩并拟合至机身硬件色彩管线；机内实时预览并可微调强度/影调/淡色/色温，后续将扩展优化校准独立入口与机内物理卤晕/颗粒成片 | 已就绪 · 持续迭代 |
| **开放式 AI 主体识别** | 遵循 EXPEED 7 社区开放主体服务标准，存储卡热载自定义 AI 模型与专属眼部追焦策略；首发支持 [FurryKON](https://github.com/ye602a/FurryKON) 兽装识别并与原厂全部主体共存 | 已就绪 · 持续迭代 |
| **跨核无线快传** | 运行于机身 Linux 协核侧的传输服务，支持 WebDrop 扫码网页直传（免装 App）、LocalSend v2 协议互通及回放按保护/星标键后台发送 | 已就绪 · 持续迭代 |

### 固件模拟器界面（`z5ii-qemu` 真实帧缓冲输出）

<table>
  <tr>
    <td width="33.3%"><img src="docs/assets/qemu_v053_home_zh.png" alt="Fenestra 统一中文原生首页" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_v053_emulora_zh.png" alt="Emulora 原生拨片与参数菜单" width="100%" /></td>
    <td width="33.3%"><img src="docs/assets/qemu_v053_wireless_zh.png" alt="无线快传原生菜单" width="100%" /></td>
  </tr>
  <tr>
    <td align="center"><sub><b>统一原生首页</b><br>右侧状态摘要 + 原厂拨片开关</sub></td>
    <td align="center"><sub><b>Emulora 胶片显影</b><br>实时预览拨片、配方与参数调节</sub></td>
    <td align="center"><sub><b>无线快传（WebDrop）</b><br>扫码直传、保护即飞与 RAW 优先</sub></td>
  </tr>
</table>

---

<a id="roadmap"></a>

## 产品路线图与架构

<p align="center">
  <img src="docs/assets/konestra_roadmap_overview.png" alt="Konestra-Z5II 产品演进路线与 Card-Boot 架构" width="100%" />
</p>

完整阶段规划、模块技术说明与社区反馈入口请查看：
- **完整产品路线图**：[`ROADMAP.md`](ROADMAP.md)
- **GitHub 讨论与需求共建**：[Discussions #2 · Konestra-Z5II 产品路线图](https://github.com/ye602a/Konestra-Z5II/discussions/2)

---

<a id="quickstart"></a>

## 离线构建与仓库结构

### 环境要求（WSL2 Ubuntu 24.04 x86_64）

需要 Python 3.12、Git、GCC 13、LLVM 21.1.8（`/usr/lib/llvm-21/bin`）及 [requirements.txt](requirements.txt) 中的依赖。详细环境配置与纯净上游 `emf37/z5ii-qemu` 离线仿真复现见 [docs/reproduce.md](docs/reproduce.md)。

```sh
export PYTHONDONTWRITEBYTECODE=1
export PATH=/usr/lib/llvm-21/bin:$PATH
python3 -B host/fetch.py --fetch --all
```

### 构建当前主线基线（`v0.5.0-beta.1`）

将 `$P0` 指向你从个人 Nikon Z5II（`C 1.20`）只读备份的完整 NOR 镜像：

```sh
# 推荐体验：Wave 1 Release（精简无调试入口）
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile v051-wave1-release --out build/v051-wave1-release
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile v051-wave1-release \
  --build build/v051-wave1-release \
  --out build/v051-wave1-release/v051-wave1-release.zplugin

# 开发者诊断：Wave 1 Dev（含 USB 遥测与开发菜单）
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile v051-wave1-dev --out build/v051-wave1-dev
python3 -B host/build_m1_zplugin.py \
  --p0 "$P0" \
  --profile v051-wave1-dev \
  --build build/v051-wave1-dev \
  --out build/v051-wave1-dev/v051-wave1-dev.zplugin
```

<details>
<summary>展开查看：仓库目录结构与离线自检命令</summary>

| 目录 | 职责 |
| :--- | :--- |
| `port-z5ii/` | Z5II 卡载运行期、固定跳板、原生菜单引擎、Safe Format、胶片/主体/无线模块 |
| `host/` | 锁版本上游拉取、多构型构建器、中文字库完整性检查、SAPLUGIN v6 打包器与只读诊断工具 |
| `targets/` | Nikon Z5II `C 1.20` 目标清单（见 [docs/template.md](docs/template.md) 与 [docs/coverage.md](docs/coverage.md)） |
| `emulation/` | 基于上游 `emf37/z5ii-qemu` 的冷启动、菜单与回归仿真脚本 |
| `tests/` | 主机双模式（`-B` / `-OB`）单测、Unicorn ARM64 校验与 GCC ASan/UBSan 测试 |

```sh
# 洁净室与许可合规审计
python3 -B tools/audit_cleanroom.py

# 主机单测（-B / -OB 双模式）
python3 -B -m unittest discover -s tests -p 'test_*.py'
python3 -OB -m unittest discover -s tests -p 'test_*.py'

# 诊断工具离线自检
python3 -B host/fx10_diag.py --demo
```

</details>

---

<a id="safety"></a>

## 上机安全与救砖指引

1. **仅限 Nikon Z5II `C 1.20`**：构建器强制校验固件指纹与挂钩前像，不匹配版本会自动拒绝生成。
2. **标准三步上机流程**：通过 [AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore) 换底前，务必先 `revert` 回纯净原厂并确认 `revertable=yes`（**严禁执行 `history purge`**）→ 刷完先**拔卡冷启 5 秒**确认原厂正常 → 再拷入同次构建的 `FENESTRA/BOOT.BIN` 与 `FENESTRA/PORTS/P_D6280B.BIN` 上机验收。
3. **随时回退原厂**：拔掉存储卡、机内开启「安全模式」，或在 SD 卡 `FENESTRA/` 下放置 0 字节 `SAFE.FLG` 重启即可回归纯净原厂固件。
4. **SAPP 紧急救砖**：若遇异常写入导致拨电源 `ON` 无响应，保持电源开关为 **`OFF`**，将仅含 `SAPPLED.BIN` 的 MBR/FAT32 救援卡插入 **Slot 2（卡槽 2）**，**先按住「监视器模式键 M（取景器左侧小键）+ AF-ON + 快门全按」再装入电池**保持数秒，即可直接唤醒 SAPP 恢复原厂备份。

---

## 致谢与许可

本项目由作者个人独立维护，并致谢 EXPEED 7 开源社区与相关项目：

- **[WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra/tree/release/v1.0)** — Card-Boot、ARM64 `EL0t` 沙箱与便携插件生态基石
- **[AnyZcam/ZFlashCore](https://github.com/AnyZcam/ZFlashCore)** — 无密钥 SAPLUGIN v6 刷写与一键回滚工具
- **[emf37/z5ii-qemu](https://github.com/emf37/z5ii-qemu)** — Nikon Z5II 完整冷启动离线仿真环境
- **[Emulora](https://github.com/ye602a/emulora)**（基于 [SpektraFilm](https://github.com/andreavolpato/spektrafilm)）与 **[FurryKON](https://github.com/ye602a/FurryKON)** — 物理胶片模拟引擎与开放式兽装主体识别项目
- **[EXPEED // 0 (`expeed-zero`)](https://github.com/ye602a/expeed-zero)** — 面向 Nikon Z5II 的独立裸机图形恢复环境探索，与本项目互补解耦
- **EXPEED 7 社区先行者**：[M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra)、[zf-mods](https://github.com/QHXWL/zf-mods)、[z8-extended](https://github.com/YCX81/z8-extended)、[zr-airdrop](https://github.com/kaconAh/zr-airdrop)

本仓库独立原创部分沿用上游 [Fenestra release/v1.0](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 的 **[PolyForm Noncommercial License 1.0.0](LICENSE)** 与 **[EXCEPTIONS.md](EXCEPTIONS.md)**（豁免商业摄影/影视拍摄与独立 `.wlm` 模块）。完整版权与依赖清单见 **[NOTICE.md](NOTICE.md)**。
