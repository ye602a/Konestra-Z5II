# Konestra-Z5II 许可与来源

本项目的独立原创部分采用 [PolyForm Noncommercial License 1.0.0](LICENSE)（`PolyForm-Noncommercial-1.0.0`）和 [商业摄影附加许可](EXCEPTIONS.md)，与上游 `WonderLantern/Fenestra release/v1.0` 保持许可一致。项目与 Nikon、RED 及下列上游项目均无隶属或背书关系。无相机固件、模块、模型、品牌或其他第三方材料的授权随本项目转移。

## 许可文本版本

根目录的 `LICENSE` 与 `EXCEPTIONS.md` 对齐 [Fenestra release/v1.0](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 的 PolyForm Noncommercial 1.0.0 与商业摄影附加许可（含独立 `.wlm` 模块豁免条款）；早期 CC 版本原说明仅作历史归档保留在 [NOTICE-CC](docs/third-party/Fenestra/NOTICE-CC)。附加许可只涵盖有权授予该许可的贡献。

## 外部构建输入

Required Notice: Fenestra (Copyright the Fenestra contributors). Not affiliated with or endorsed by Nikon or RED.

本次使用的 [Fenestra release/v1.0 固定提交](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 采用 PolyForm Noncommercial 1.0.0。依赖的原始 [LICENSE](docs/third-party/Fenestra/LICENSE)、[NOTICE](docs/third-party/Fenestra/NOTICE) 和 [EXCEPTIONS.md](docs/third-party/Fenestra/EXCEPTIONS.md) 单独保留。上游 Loader、Core、SDK、通用平台代码与示例保留上游条款。临时构建副本调整加载事件和入口占位，测试副本可按宿主平台调整地址分配。上游检出目录保持原样。

独立编写且不含 Fenestra 源码的 `.wlm` 模块（如 [FurryKON](https://github.com/ye602a/FurryKON) 独立验证模块）依 `EXCEPTIONS.md` 保留各自作者的许可条款。构建生成的组合二进制、临时补丁片段及 WLM 仅留在本地，未包含在可分发的源文件清单中。对外分发组合产物前需另行核对全部适用条款。

单底座配置 `m4-furrykon` 从外部只读的 [FurryKON `z5ii/sd_loader/`](https://github.com/ye602a/FurryKON/blob/main/z5ii/sd_loader/LICENSE-DUAL.md)（7 个 SHA-256 锁定输入）取用通用 SD 754 加载器观察器、事务、校验与遥测源码，并在临时构建副本中适配 `Konestra-Z5II` 单底座。FurryKON 唯一作者 `ye602a` 已通过 `z5ii/sd_loader/LICENSE-DUAL.md` 对该通用加载器目录授予 **CC BY-NC-SA 4.0 OR PolyForm-Noncommercial-1.0.0** 双许可（均含商业摄影附加许可），因此 `Konestra-Z5II` 在 `PolyForm-Noncommercial-1.0.0` 下整合构建上述通用加载器源码不存在许可冲突。

实验配置 `m5a-furrykon`（12 单元完整活体共存）进一步从用户自备的外部只读 FurryKON `v1.4.0` 构建规范与资源目录读取并核验后处理片段、排序表切片及四枚狼头 PNG，由纯 SD Port 提供图标覆盖；FurryKON 的模型权重、曲线、图标与特定对焦后处理资产仍独立保留在 FurryKON 仓库的 `CC BY-NC-SA 4.0` 与 `EXCEPTIONS.md` 之下。本仓库不包含任何模型权重、原厂固件字节或预编译刷机包。

[QEMU](https://www.qemu.org/) 与 [emf37 的 Z5II 补丁组](https://github.com/emf37/z5ii-qemu/pull/2) 在独立的临时目录编译，保留各自的 GPL 等许可。其他对照仓库与外部 `.wlm` 测试模块只作为外部只读输入。各项目版本见 [锁定清单](docs/upstream.lock.json)。
