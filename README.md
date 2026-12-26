# fenestra-z5ii

Nikon Z5II C 1.20 的 **QEMU 专用** Fenestra v1.0 移植。它从虚拟 Slot 1 的 FAT32 分区读取通用 Core、机型 Port 和两个指定的 portable EL0 模块。M1 另有离线差分打包及 FX10 诊断工具。仓库不含相机写入器、固件镜像、模型或设备标识。

| 接口 | 值 | 验证范围 |
|---|---:|---|
| Loader | ABI 3 | 只在事件 25 且卡可读时加载，禁用早期同步等待 |
| Core / Port | v3 | 固定版本通用 Core，645 个导出，基线 Port 35 个导入，菜单 Port 40 个导入 |
| WLM | v2 | portable 身份，完整包 SHA-256，单独检查能力和大小 |
| EL0 Service | ABI 1 | 原生任务、私有地址空间、受限服务、返回及中断恢复 |
| 虚拟存储 | FAT32 | 1 GiB 与 4 GiB 稀疏卡，MBR 分区起始扇区 8192，每簇 8 扇区 |

## Gate 1　M1 独立构建与验证

沿用[复现实验](docs/reproduce.md)和[菜单实验](docs/native-menu.md)的私有输入、LLVM 21、FAT 工具和带 scanout 的 Phase 5 实验目录。下列命令在仓库根运行，P0、LI、LAB、POC 指向本地输入，POC 采用基线固定的 7,540 字节外部样例。M1 的最小卡只需 BOOT、对应 Port 和 hello.wlm。

```sh
python3 -B host/build.py --p0 "$P0" --m1
python3 -B host/build.py --p0 "$P0" --m1 --m1-profile m1-core --out build/m1-core
Z5II_P0="$P0" python3 -OB -m unittest discover -s tests -p 'test_*.py'
python3 -B tests/m1_arm64.py --p0 "$P0" build/m1-core build/m1
python3 -B emulation/m1.py --lab "$LAB" --p0 "$P0" --li "$LI" --poc "$POC" --build build/m1
for mode in full no-card safe-flg safe omit-poc; do
  python3 -B emulation/m1.py --lab "$LAB" --p0 "$P0" --li "$LI" --poc "$POC" --build build/m1-core --mode "$mode" || exit 1
done
python3 -B host/fx10_diag.py --demo
```

默认 M1 输出为 `build/m1`，默认配置为 `m1-menu`。两种配置共享静态 PTP 尾和异步加载器，只有菜单配置接入扩展文本。加载器按启动槽位响应卸载事件。保护文件优先用 `SAFE.FLG`，同时核查 `SAFE.FLAG`。固件拒绝长扩展名时，目录核验遇到无法排除的 .FLA 短名也会停机。两个工作槽均只使用一次，栈常驻至关机。

`host/build_m1_zplugin.py` 只对本地原始 P0 和匹配的 M1 构建进行离线打包与回放。构建中的片段保留零占位。QEMU 和打包器在内存中按原始镜像补齐跳板。既有 R105、R106 命令及输出目录不变。真机写入、恢复、USB 传输与 exFAT 均未验收。

## Phase 5　原生菜单与交互

[菜单复现和按键表](docs/native-menu.md) · [最终 13 组冷启动](docs/evidence/menu/r106/results.json) · [含原厂定时器和窗口的复核](docs/evidence/menu/r106/accept.json) · [10 轮单线程](docs/evidence/menu/r106/extra/cycles.json) · [10 轮多线程且关闭探针](docs/evidence/menu/r106/extra/cycles-mt.json)

菜单版使用独立的 `build/ui` 和独立 QEMU。合成传感器提供平场输入，原厂客机绘制拍摄预览、设定菜单、Fenestra 和 Hello。主路径保持 VR 原样，不启用就绪辅助。首次从预览按 MENU、左、下四次、右三次进入 Hello，按 OK、中央键或右键激活，左键或 Back 返回。回到设定页后按两次 MENU 退到预览。

自由窗口在 30 秒无操作后自动暂停 QEMU，下一次按键继续。原厂定时器测试不启用这项功能，实测在 c3 中将菜单自动关闭时间设为 5 分钟后，静置 100 秒仍可激活并返回。

两次 10 轮测试各发送 107 次按键，保存 108 帧。逐对核对页面、EL0 模块状态、PNG 和 RGB。最终均为 10 次激活、37 次 SVC，CPU0–2 未见 abort。缺失或损坏 Hello 的两组使用原厂菜单。随仓只提供数值和摘要，图像由复现者保存在仓库外。

## R105　无界面基线

[1 GiB 主场景](docs/evidence/trials/full.json) 放行后 7.36 秒到达最终就绪状态，随后持续观察 900.09 秒。RTOS 三个核持续处理中断，零 abort。CPU3 的 Linux 异常另计。两个模块分别完成 3、14 次服务调用。四个载荷的 763 个数据扇区全部被读取，[原厂对照](docs/evidence/trials/stock.json) 读取其中 0 个。

| 类别 | 次数 | 验收条件 |
|---|---:|---|
| 完整执行 | 11 | 两次 EL0 会话均完成，包括四处保护标志和两种 SDHC 布局 |
| 预期拒绝 | 8 | 任一载荷缺失或内容变化，停在相应阶段，两个模块均未启动 |
| 对照 | 2 | 原厂客机和无卡客机均未启动载荷 |

[分散布局](docs/evidence/sdhc/split.json) 的 375 个载荷扇区位于 2 GiB 及以上。离线程序由连续分配的起始位置和分散规则重建扇区顺序，核验摘要、重叠情况及高位读取计数。

## 从哪里开始

- [目标清单](targets/z5ii-c120.json) 和 [模板对照](docs/template.md) 给出 80 个函数、6 张表、126 个辅助地址与 68 个 Port 字段。辅助地址包括 21 处观测点，不能直接调用。地址清单覆盖不代表这些功能已接入。
- [符号对照](docs/coverage.md) 分列静态证据、隔离调用和 QEMU 命中。`LIVE_VERIFIED` 仅引用输入方此前的实机记录。
- [设计说明](docs/design.md) 记录启动阻塞、挂载事件、模块别名、权限、会话和真机门禁。
- [复现实验](docs/reproduce.md) 包含 WSL2、LLVM 21、上游固定版本、物理输入只读要求、回归和失败定位方法。
- [回归摘要](docs/evidence/trials/results.json) 及 [主场景明细](docs/evidence/trials/full.json) 可用下列命令离线重验。只需 Python 3.12，无需固件、联网、编译工具或真实设备。

```sh
python3 -B emulation/replay.py --sdhc docs/evidence/sdhc
python3 -B -m unittest discover -s tests -p test_receipts.py
python3 -B emulation/menu_accept.py
python3 -B -m unittest discover -s tests -p test_menu.py
python3 -B tools/coverage.py --markdown
```

重验读取已有记录并重新计算判定条件。实际冷启动需要另行按复现文档准备私有输入。主回归覆盖 19 组，SDHC 的两个扩展场景单列。[本仓测试](docs/evidence/host.json) 和 [上游测试](docs/evidence/upstream-tests.json) 分开统计，后者有三项需要其他机型的固件。`docs/evidence/diagnostics.json`、`first-*.json`、`preliminary.json` 和 `extended.json` 仅用于追踪修复过程。

## 可用边界

卡目录固定为 `FENESTRA/BOOT.BIN`、`FENESTRA/PORTS/P_D6280B.BIN`、`FENESTRA/hello.wlm`、`FENESTRA/furrykon_fenestra_poc.wlm`。外部 PoC 从仓库外部按需只读装入，`demo.wlm` 仅做编译和主机解析验证。无界面基线的 `hello` 验收 Core 中的页面与动作。菜单版进一步运行固定 Hello 示例的 EL0 轮询和激活，再交由 APPMENU 绘制。PoC 覆盖找不到资源和检测到保护标志两条路径。

当前菜单桥仅适配固定示例。尚未验证真实机身菜单、USB、IPU、NVM、硬件退出回收或任意模块执行能力。原厂系统在一次性虚拟卡上可能更新元数据。本项目只向白名单会话授予必要的只读文件服务。不要把片段、测试卡目录或输出复制到相机上使用。

## 许可

本仓独立原创部分与上游 [Fenestra release/v1.0](https://github.com/WonderLantern/Fenestra/tree/5e19c9614639404f9de38d752e8d8ab61d6b0a0a) 对齐，统一采用 [PolyForm Noncommercial License 1.0.0](LICENSE) 及 [EXCEPTIONS.md](EXCEPTIONS.md)（含商业摄影许可与独立 `.wlm` 模块豁免）。外部构建输入保留各自许可，详见 [NOTICE.md](NOTICE.md)。源码交付不含 SDK、QEMU、PoC 或链接后的程序。
