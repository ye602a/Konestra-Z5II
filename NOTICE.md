# Konestra-Z5II 许可与来源

本项目的独立原创部分采用 [PolyForm Noncommercial License 1.0.0](LICENSE)（`PolyForm-Noncommercial-1.0.0`）和 [商业摄影附加许可](EXCEPTIONS.md)，与上游 `WonderLantern/Fenestra release/v1.0` 保持许可一致。项目与 Nikon、RED 及下列上游项目均无隶属或背书关系。无相机固件、模块、模型、品牌或其他第三方材料的授权随本项目转移。

## 许可文本版本

根目录的 `LICENSE` 与 `EXCEPTIONS.md` 对齐 [Fenestra release/v1.0](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 的 PolyForm Noncommercial 1.0.0 与商业摄影附加许可（含独立 `.wlm` 模块豁免条款）；早期 CC 版本原说明仅作历史归档保留在 [NOTICE-CC](docs/third-party/Fenestra/NOTICE-CC)。附加许可只涵盖有权授予该许可的贡献。

## 外部构建输入

Required Notice: Fenestra (Copyright the Fenestra contributors). Not affiliated with or endorsed by Nikon or RED.

本次使用的 [Fenestra release/v1.0 固定提交](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 采用 PolyForm Noncommercial 1.0.0。依赖的原始 [LICENSE](docs/third-party/Fenestra/LICENSE)、[NOTICE](docs/third-party/Fenestra/NOTICE) 和 [EXCEPTIONS.md](docs/third-party/Fenestra/EXCEPTIONS.md) 单独保留。上游 Loader、Core、SDK、通用平台代码与示例保留上游条款。临时构建副本调整加载事件和入口占位，测试副本可按宿主平台调整地址分配。上游检出目录保持原样。

独立编写且不含 Fenestra 源码的 `.wlm` 模块（如 [FurryKON](https://github.com/ye602a/FurryKON) 独立验证模块）依 `EXCEPTIONS.md` 保留各自作者的许可条款。构建生成的组合二进制、临时补丁片段及 WLM 仅留在本地，未包含在可分发的源文件清单中。对外分发组合产物前需另行核对全部适用条款。

实验配置 `m4-furrykon` 和 `m5a-furrykon` 从外部只读的 FurryKON v1.4.0 B4-2 SD Loader 取用固定版本的观察器、事务、校验和遥测源码，在临时构建副本中适配单底座。`m5a-furrykon` 还会从同版本的构建规范和资源目录读取并核验 A+、ROI、BH-02d、BA2 Top-32 切片及四枚狼头 PNG，重定位后处理代码并由 SD Port 提供图标。外部材料沿用 FurryKON 的 CC BY-NC-SA 4.0 和 EXCEPTIONS.md。此组合产物仅供本地离线验证，未经分发许可复核和独立安全审计，禁止用于实机。

[QEMU](https://www.qemu.org/) 与 [emf37 的 Z5II 补丁组](https://github.com/emf37/z5ii-qemu/pull/2) 在独立的临时目录编译，保留各自的 GPL 等许可。其他对照仓库与外部 `.wlm` 测试模块只作为外部只读输入。各项目版本见 [锁定清单](docs/upstream.lock.json)。
