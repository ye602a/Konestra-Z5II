# 与 Z6III C 2.01 模板逐项对照

固定模板为 [WonderLantern/Fenestra 的 z63-c201.json](https://github.com/WonderLantern/Fenestra/blob/5e19c9614639404f9de38d752e8d8ab61d6b0a0a/targets/z63-c201.json)。`tools/verify_z5ii_profile.py --template` 对规范化后的整份模板验 SHA-256，并对函数、数据表、Port 和六个原始入口做键集合比较。下表覆盖上游的 33 个顶层键。移植清单描述的是 C 1.20 仿真目标，不能直接交给上游通用刷写构建器。

| 模板键 | 处理方式 | 核验与限制 |
|---|---|---|
| schema | 自有仿真格式 | `fenestra-z5ii.emulation-profile/v1`。保留半结构化证据，省去所有原始指令字。 |
| target | 实现 | `z5ii-c120`，明确 `emulation_only`。 |
| order | 不注册 | 本仓只有一个目标，未写入上游排序。 |
| default | 不注册 | 不会替换任何默认相机。 |
| family | 实现 | `z5ii`。 |
| model | 实现 | Nikon Z5II。 |
| version | 实现 | C 1.20。 |
| bytes | 核验 | EG 共 79,915,381 字节，P0 为 128 MiB。 |
| nor_layout_offset | 只读核验 | EG 偏移 `0x4be6790`，三条 40 字节分区记录连续覆盖 P0。 |
| sha256 | 核验 | 使用 EG 摘要，绝不把 P0 的个体设置区当成软件身份。 |
| module_identity | 核验 | 对机型为 EG 身份。portable 模块另验 SDK 身份。 |
| ddr_range | 核验 | `[0xa00000000, 0xa40000000)`，执行边界另在主机、Core 与 Port 校验。 |
| functions | 对齐 | 全部 80 个名称一一对应。地址指纹、寄存器读取、栈帧和独立调用范围见主清单。 |
| tables | 对齐 | 6 个名称均有地址与长度。区分只读区、启动复制的初值和依赖代码交叉引用的零初始化区。 |
| native_pages | 对齐 | 逐条读取 96 字节页记录，核对三个缺口和停止编号。 |
| port | 对齐 | 68 个键中 43 个地址别名，25 个参数。`MENU_BACK_CALLBACK=0` 选择 SDK 的空回调，无地址含义。 |
| zplugin | 不启用 | 无真机插件封装，不推定硬件产品标识和地区字段。 |
| ptp_identity | 未验收 | 不引入未经真机枚举的设备字符串。版本参数 120 只反映软件版本。 |
| card_boot_hooks | 对齐 | 驱动索引、就绪检查与调用顺序由固件调用点核实。 |
| card_capacity | 只读核验 | 三段调用、30 项循环与错误分支。未改卷容量。 |
| capture_provider | 不启用 | 上游模板为空。IPU 仅保留已有地址依据。 |
| build | 本地实现 | `host/build.py` 输出独立片段及 SD 载荷。没有 MAIN 文件或设备写入工具。 |
| abi_evidence | 本地实现 | `tests/abi.c`、`tests/arm64_calls.py`、`docs/evidence/`。 |
| builder_spec | 本地实现 | 临时解出固定 SDK。Core 保持上游实现，Port 只接通两份允许的包。 |
| ui_condition_abi | 对齐 | 168 字节内部窗口，x20 为页面，x22 为事件项。程序只保存哈希。 |
| displaced_sites | 六项对齐 | 键名沿用模板供查表，值是本机型符号名。只有系统分发点在 QEMU 内存里使用。 |
| card_format | 只读对位 | `card.format`、`card.format-mbr`、`card.resolve`、`card.mkdir`、`card.rmdir`、`card.setattr` 通过静态证据核验。未构建格式化钩子，未执行格式化。 |
| nvm_guard | 排除 | 不建立实机非易失配置读写或擦除路径。不得把当前版本当作具备持久化保护的移植。 |
| nor_access | 排除 | 无物理存储访问后端。 |
| nor_cpu | 排除 | 通用 MMU、锁、中断入口在 80 项内核验。没有运行硬件存储事务和多核停机协议。 |
| nor_resource | 排除 | 未实现固件资源写入或切换。 |
| font_sites | 只读核验 | 九处加锁和解锁，另验布局、度量、选择函数与字体根。未渲染相机字体。 |
| ui_dispatch_sites | 只读核验 | 五组等待和轮询、传参偏移、四处唤醒掩码与事件组调用。不安装唤醒钩子。 |

## 范围说明

`LIVE_VERIFIED` 只沿用提供方明确给出的历史实机记录。`STATIC_HIGH` 要求可复核的机型指纹及语义或独立交叉证据。QEMU 和 Unicorn 的执行证据另列，不能转成实机等级。`STATIC_MEDIUM` 用于保留有依据但语义尚未充分排除歧义的候选，`MISSING` 只能配空地址。明确排除的构建能力不参与函数清单的分母。

`Port` 的 ABI 版本和方向与固定 SDK 对齐。显示、字体与界面分发配置仅保留结构占位。没有启用通用插件目录、菜单接管、多机型启动、持久化、相机控制、文件写入或外部 PTP 通道。非白名单模块不会得到执行权限。
