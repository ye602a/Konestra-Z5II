/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Complete v0.6.0 bilingual [?] Help bank (immutable UTF-16LE .rodata).
 * Zero Resources RAM overhead: resolved directly by text() from static ROM/PIE.
 * Every note fits Nikon Page 7's 594x348 px help box (<= 8 lines, no scroll needed).
 *
 * Macro: V060_HELP(id, zh_u16, en_u16)
 */

/* Setup Menu Row 0 (Fenestra entry) & shared Back */
V060_HELP(SETUP_ENTRY,
    u"打开 Konestra / Fenestra\n扩展菜单，管理主体识别、胶\n片模拟、取景显示、无线快传\n与机身操控增强。\n拔卡后自动恢复尼康原厂状态。",
    "Open Konestra / Fenestra settings for\nAF subjects, Emulora film simulation,\nviewfinder HUD, WebDrop, and controls.\nRemoving the card restores stock behavior.")

V060_HELP(BACK,
    u"返回上一级菜单。",
    "Return to the previous menu page.")

/* Home Page (ZUI_MAIN) categories */
V060_HELP(HOME_AF,
    u"管理存储卡上的 FurryKON 开\n放主体模型与槽位切换，配置\n多眼追焦策略与专属图标。\n保留原厂全部侦测主体，按 OK\n进入。",
    "Manage SD-loaded FurryKON AF subject\nmodels (slots 1-8), BH-02d tracking, and\ncustom icon. All stock subjects remain\navailable.")

V060_HELP(HOME_COLOR,
    u"Emulora (Spektra) 物理胶片\n模拟中心：配置实时取景配方、\n强度、淡色、色温、独立优化\n校准入口、成片卤晕颗粒与快\n门音。",
    "Emulora (Spektra) film simulation:\nconfigure live preview stock, strength,\ntone, warmth, Picture Control entry,\nstill halation/grain, date, and sound.")

V060_HELP(HOME_SHOOT,
    u"配置取景器与背屏显示增强：\n电量百分比、实时焦距、构图\n参考线、原厂 9 档网格、长曝\n游标与对焦框配色。",
    "Configure viewfinder and LCD overlays:\nbattery %, focal length HUD, frame\nguides, native 9-grid, long-exposure\ncursor, and focus box color.")

V060_HELP(HOME_WIRELESS,
    u"跨核无线快传服务：支持扫码\n网页直传(WebDrop)、\nLocalSend v2 局域网互传以\n及回放按保护键静默后台发送。",
    "On-camera wireless transfer: WebDrop\nQR browser pull, LocalSend v2 LAN push,\nand Protect-to-Fly background queue.")

V060_HELP(HOME_SYSTEM,
    u"机身按键与边界扩展：PC 英文\n键盘、USB-C 回放解锁、关闭\n自动 DX 裁切、高亮测光微调\n与 Fn1+Fn2 组合快捷键。",
    "Camera controls and limits: QWERTY\ninput, USB-C playback unlock, auto DX\ncrop override, highlight metering bias,\nand Fn1+Fn2 virtual Fn3.")

V060_HELP(HOME_SAFE,
    u"开启后在卡上写入 SAFE.FLG，\n下次开机暂停加载所有扩展模\n块并恢复纯原厂运行。\n若升级后出现异常，可随时开\n启应急自救。",
    "Writes SAFE.FLG on the card so the next\nboot skips all extensions and runs pure\nstock firmware. Use for instant recovery.")

V060_HELP(HOME_ABOUT,
    u"查看 Konestra-Z5II 版本号、\n开放底座与开源社区项目信息。",
    "View Konestra-Z5II version, Fenestra\nopen base, and community project links.")

V060_HELP(HOME_DEV,
    u"开发者调试页：查看 2A 实时\n预览统计、主体服务状态与演\n示模块入口。\n仅开发版构建显示此菜单。",
    "Developer diagnostics: 2A preview hook\ncounters, ZSP status, and demo module\ntriggers. Shown on Dev builds only.")

/* Subpage 0: W_AF (FurryKON AF) */
V060_HELP(AF_SLOT0,
    u"切换回尼康原厂默认飞机主体\n模型，不加载存储卡上的第三\n方模型包。",
    "Restore Nikon's stock Airplane subject\nmodel without loading any SD model pack.")

V060_HELP(AF_SLOT_PACK,
    u"选择此槽位中的存储卡主体模\n型 (.ZSP)。\n切换在后台安全完成，仅替换\n当前主体权重，不影响其他原\n厂侦测类别。",
    "Select this SD card subject model pack\n(.ZSP). Hot-swapped safely in the\nbackground without altering other stock\nAF subject categories.")

V060_HELP(AF_SLOT_EMPTY,
    u"此槽位尚未安装模型文件。\n请使用 FPW Tool 将合法\n.ZSP 模型包放入卡上\nFURRYKON 目录后重启查看。",
    "No valid model pack in this slot.\nCopy a verified .ZSP pack into the\nFURRYKON folder on the card and reopen.")

V060_HELP(AF_STATUS,
    u"显示当前生效的主体槽位及切\n换状态。\n若提示退回取景再试，请半按\n快门返回取景画面待对焦空闲\n后再切换。",
    "Shows the active subject slot and swap\nstate. If busy, return to Live View\nbriefly and retry.")

V060_HELP(AF_BH02D,
    u"启用 FurryKON BH-02d 多眼\n追焦策略：在多角色或短暂遮\n挡场景下稳定锁定目标眼部，\n减少焦点在远近主体间频繁跳\n动。",
    "Enable FurryKON BH-02d eye-tracking:\nstabilizes multi-subject eye lock and\nreduces focus jumping during brief\nocclusion.")

V060_HELP(AF_ICON,
    u"启用自定义兽装主体图标，在\n取景画面与主体侦测选项中替\n代原厂飞机图标。\n纯内存替换，拔卡即恢复原厂\n图标。",
    "Replace the stock Airplane icon with\nthe custom Wolf/Furry icon in Live View\nand menus. RAM-only; card removal\nrestores stock.")

V060_HELP(AF_BHP1,
    u"只读诊断计数：显示 BH-02d\n运行状态、进入次数 (E)、发\n布次数 (P) 与保持次数 (H)。",
    "Read-only telemetry showing BH-02d\nactive flag, entry (E), publish (P), and\nhold (H) frame counters.")

/* Subpage 1: W_COLOR (Full Emulora / Spektra) */
V060_HELP(COLOR_PREVIEW,
    u"在拍照取景与直出成片中实时\n启用 Emulora物理胶片色彩。\n关闭后立即全量还原原厂色彩\n矩阵与曲线，零残留。",
    "Enable real-time Emulora film color in\nLive View and JPEG output. Turning off\nrestores all 10 stock ISP color tables\nwith zero residue.")

V060_HELP(COLOR_STOCK,
    u"轮换存储卡\nFENESTRA/EMULORA 目录中的\n.2A 胶片配方（最多 32 款）。\n配方由桌面端全光谱模拟拟合\n生成，按 OK 切换下一款。",
    "Cycle .2A film recipes scanned from\nFENESTRA/EMULORA (up to 32). Fitted\noffline by desktop full-spectrum film\nmodeling.")

V060_HELP(COLOR_STRENGTH,
    u"调整当前胶片色彩混合强度（\n0% 至 100%）。\n设为 0% 时完全直通原厂色彩，\n不改变任何暗部或高光节点。",
    "Blend film look strength from 0% to\n100% against stock color. At 0%, native\ncurves pass through untouched.")

V060_HELP(COLOR_TONE,
    u"微调胶片影调与暗部褪色风格：\n标准、柔和淡色（微提黑位）、\n低对比或高对比，实时同步到\n取景画面。",
    "Adjust film tone curve: Normal, Fade\n(lifted blacks), Soft (low contrast), or\nHigh contrast. Updates Live View live.")

V060_HELP(COLOR_WARMTH,
    u"按 -2 至 +2 档调整中灰与高\n光的冷暖倾向，不改动相机原\n厂白平衡设定。",
    "Shift midtone/highlight color warmth\nfrom Cool -2 to Warm +2 without altering\nthe camera's native White Balance.")

V060_HELP(COLOR_PC_ENTRY,
    u"选择胶片模拟在优化校准中的\n接入方式：独立入口不占用原\n厂自然；C1-C9 可按槽匹配\nC01-C09 配方；自然为兼容模\n式。",
    "Choose Picture Control integration:\nDedicated entry leaves Neutral untouched;\nC1-C9 binds custom slots C01-C09;\nNeutral is legacy fallback.")

V060_HELP(COLOR_HIDE_C20,
    u"隐藏尼康菜单与 i 菜单中 20\n个预设创意优化校准，缩短滚\n动列表，方便快速切换常用与\n自定义配方。不修改已拍照片。",
    "Hide Nikon's 20 preset Creative Picture\nControls from menus and i-menu for\nfaster browsing. Non-destructive and\nreverts on card removal.")

V060_HELP(COLOR_HALATION,
    u"在单拍成片高光边缘叠加模拟\n胶片片基反光产生的局部暖红\n卤晕效果。\n仅作用于直出 JPG，RAW (\n.NEF) 原封不动。",
    "Add subtle red-amber highlight bloom\nsimulating film base halation on stills.\nApplied to still JPG only; RAW (.NEF)\nremains 100% untouched.")

V060_HELP(COLOR_GRAIN,
    u"为单拍直出成片添加随亮度密\n度变化的有机胶片颗粒（细腻\n/ 标准 / 粗粒）。\n仅作用于直出 JPG，RAW (\n.NEF) 原封不动。",
    "Add luminance-responsive organic film\ngrain (Fine / Medium / Coarse) on stills.\nApplied to still JPG only; RAW (.NEF)\nremains 100% untouched.")

V060_HELP(COLOR_DATE,
    u"在单拍直出成片右下角印制复\n古 7 段数码胶片日期（'YY MM\nDD 或 YYYY.MM.DD）。\n仅作用于直出 JPG，RAW (\n.NEF) 原封不动。",
    "Imprint a retro 7-segment film date\nstamp ('YY MM DD or YYYY.MM.DD) on\nstills. Applied to still JPG only; RAW\n(.NEF) remains 100% untouched.")

V060_HELP(COLOR_WAV,
    u"用存储卡自定义短音频（<=600\nms）替换单拍电子快门与过片\n机械声。\n连拍、静音、录像与慢门自动\n退回原厂防卡死。",
    "Replace single-shot electronic shutter\nsound with SD WAV audio (<=600 ms).\nAuto-bypasses in burst, silent, video,\nand slow-shutter modes for safety.")

/* Subpage 2: W_SHOOT (Viewfinder & Display) */
V060_HELP(SHOOT_BATT,
    u"在拍照取景画面角落叠加 1%\n精准电池电量数字百分比（外\n接供电时同步标示）。\n默认关闭，不占用录像或回放\n画面。",
    "Show exact 1% battery percentage HUD in\nLive View (with EXT indicator on USB-PD).\nDefault OFF; clears automatically outside\nLive View.")

V060_HELP(SHOOT_FOCAL,
    u"在取景与视频待机画面实时显\n示当前镜头精确焦距（mm），\n便于变焦构图与定焦复现。\n转接无触点镜头时不显示。",
    "Display real-time lens focal length (mm)\nin Live View and video standby. Hidden\nautomatically on unchipped manual lenses.")

V060_HELP(SHOOT_GUIDES,
    u"在取景器叠加非破坏性构图参\n考框线：2.39:1 电影宽幅、\n65:24 宽画幅、4:3 或1:1 比\n例。不裁切实际保存的照片。",
    "Overlay non-destructive aspect frame\nguides in Live View: 2.39:1 Cinema,\n65:24 XPan, 4:3, or 1:1 ratio.\nSaved photos are never cropped.")

V060_HELP(SHOOT_GRID9,
    u"解锁尼康原厂自定义设定 d16\n/ g17 全部9 档构图网格（纯\nRAM 扩展，零写固件）。\n开启后直接前往原厂网格菜单\n选用。",
    "Unlock all 9 native Nikon framing grids\nin Custom Settings d16 / g17 (RAM-only,\nzero NVRAM writes). Select your grid\ndirectly in Nikon's native menu.")

V060_HELP(SHOOT_LONGEXP,
    u"长曝光黑屏期间居中显示矢量\n大字倒计时：2B 为暗房/星野\n精密滚动游标，2C 为极简纯黑\n大字（光污染降低 85% 以上）。",
    "Show crisp vector countdown during black\nlong exposures: 2B Darkroom/Astro cursor\nor 2C minimal black digits (>85% less\nstray light). Frees RAM on finish.")

V060_HELP(SHOOT_FOCUSBOX,
    u"自定义空闲单点对焦框的高对\n比配色：纯白配细黑边或高亮\n青色，在红妆、晚霞与暗光霓\n虹背景下更清晰易辨。",
    "Change idle AF focus box color to high-\ncontrast White (black outline) or Cyan\nfor clear visibility against red, neon,\nor sunset scenes.")

/* Subpage 3: W_WIRELESS (WebDrop / LocalSend) */
V060_HELP(WD_POWER,
    u"启停机内无线快传服务。开启\n前请先在尼康网络菜单中打开\n机身 Wi-Fi；服务仅以被动只\n读方式借用网络，关闭即刻释\n放。",
    "Start or stop WebDrop wireless service.\nEnable Nikon Wi-Fi first; uses passive\nBORROW mode and releases cleanly on stop\nwith zero deadlock.")

V060_HELP(WD_QR,
    u"在背屏显示暗房窄边配对二维\n码：手机扫码即可用浏览器免\n装 App 拉取原图。\n无线服务未就绪时此项自动变\n灰。",
    "Show the high-contrast pairing QR code\non LCD so any phone browser pulls photos\nwithout an app. Grayed while service is\nidle.")

V060_HELP(WD_P2F,
    u"开启保护即飞后，在回放界面\n按机身保护键（钥匙键）即可\n将当前照片自动加入后台静默\n传输队列，不修改原始照片文\n件。",
    "When ON, pressing Protect (Key button)\nin playback queues that photo for silent\nbackground wireless transfer. Photos on\ncard stay read-only.")

V060_HELP(WD_RAW,
    u"在 RAW+JPG 双格式拍摄时优先\n传输原始.NEF 文件；关闭则优\n先传体积更小的 JPG以获得更\n快直出传图速度。",
    "Prefer sending .NEF RAW when shooting\nRAW+JPG pairs. Turn OFF to send faster\nJPG previews instead.")

V060_HELP(WD_MODE,
    u"切换传输连接策略：自动（优\n先 LocalSend局域网，无设备\n时转扫码）、仅扫码网页或捕\n获门户模式。",
    "Cycle transfer mode: Auto (LocalSend\nLAN with QR fallback), AP QR browser\nonly, or Captive Portal mode.")

V060_HELP(WD_STATUS,
    u"只读状态栏：显示无线服务地\n址、端口、热点名或发现的\nLocalSend 接收端名称。\n发现设备时按 OK 可推送照片。",
    "Live status: shows IP:port, AP SSID, or\ndiscovered LocalSend peer name. Press OK\nwhen a peer is shown to push.")

V060_HELP(WD_PROGRESS,
    u"只读进度栏：显示当前传输文\n件名、已发送字节数、配对\nPIN 码或保护即飞队列统计。",
    "Read-only progress: current filename,\nbytes sent, pairing PIN, or Protect-to-\nFly queued/sent counts.")

V060_HELP(WD_STOP,
    u"立即停止无线快传后台服务并\n清除二维码覆盖层。服务已待\n机时此项自动变灰。",
    "Immediately stop wireless transfer and\nclear any QR overlay. Grayed when the\nservice is already standby.")

/* Subpage 4: W_SYSTEM (Controls & System) */
V060_HELP(SYS_QWERTY,
    u"将机身文字输入键盘从原厂\nABC 顺序切换为标准电脑\nQWERTY 英文布局，输入文件名、\n版权信息与 Wi-Fi 密码更顺手。",
    "Switch the on-screen keyboard from ABC\nto standard PC QWERTY layout for faster\ncopyright, filename, and Wi-Fi entry.")

V060_HELP(SYS_USBC,
    u"连接 USB-C 电脑或供电线时解\n除机身回放与菜单操作锁定，\n支持边供电或联机边审片与调\n参。不影响标准 MTP 文件传输。",
    "Unlock camera playback and menus while\nconnected over USB-C to a PC or power\nsupply. Standard MTP transfers continue\nto work normally.")

V060_HELP(SYS_NO_DX,
    u"安装 APS-C (DX) 镜头时不再\n强制自动裁切为 DX，允许使用\n全画幅 FX 区域拍摄。\n注意：小像场 DX 镜头在全幅\n下会有明显暗角。",
    "Stop auto-switching to DX crop when a\nDX lens is mounted, letting you shoot\nfull FX area. Note: most DX lenses show\nheavy mechanical vignetting on FX.")

V060_HELP(SYS_HL_METER,
    u"将尼康高亮重点测光基准微调\n范围从原厂±1 EV 扩展至 ±2\nEV（0.5 EV 步进）。\n保护高光不溢出时可更灵活控\n制整体亮度。",
    "Extend Highlight-weighted metering bias\nbeyond stock +/-1 EV up to +/-2 EV (0.5 EV\nsteps) for finer highlight protection.")

V060_HELP(SYS_FN3,
    u"为没有独立 Fn3 实体键的\nZ5II 补齐组合键：同时按下\nFn1+Fn2 触发虚拟 Fn3 功能，\n单按原功能不变，双键全松后\n可再次触发。",
    "Pressing Fn1+Fn2 together triggers\nvirtual Fn3 on Z5II. Single presses keep\ntheir normal roles; release both buttons\nbefore the next chord.")

/* Subpage 5: W_ABOUT */
V060_HELP(ABOUT_VER,
    u"当前运行的 Konestra-Z5II\n扩展版本号。\n插卡加载至内存运行，拔卡即\n回原厂固件。",
    "Active Konestra-Z5II build version.\nRuns from SD card in RAM; card removal\nrestores stock firmware.")

V060_HELP(ABOUT_BASE,
    u"基于 Fenestra 开放式相机插\n件底座构建，遵循标准原生菜\n单与低电量写卡保护契约。",
    "Built on the Fenestra open camera base\nwith native Nikon UI widgets and >10%\nbattery write-guard protection.")

V060_HELP(ABOUT_MODULES,
    u"集成 FurryKON 开放主体识别、\nEmulora (Spektra) 物理胶片\n模拟与WebDrop 无线快传。",
    "Integrates FurryKON open AF, Emulora\n(Spektra) physical film simulation, and\nWebDrop wireless transfer.")

V060_HELP(ABOUT_LICENSE,
    u"纯洁净室开源非盈利项目，不\n含任何厂商固件字节或密钥，\n由摄影师社区共享共建。",
    "Clean-room open-source non-profit\nproject containing zero vendor bytes or\nkeys, built with the camera community.")

V060_HELP(ABOUT_REPO,
    u"项目公开源码与使用文档主页：\ngithub.com/ye602a/Konestra-Z5II",
    "Public source code and documentation:\ngithub.com/ye602a/Konestra-Z5II")

/* Subpage 6: W_DEV (Dev build only) */
V060_HELP(DEV_DEMO,
    u"启动或暂停演示模块 (\ndemo.wlm) 画面测试，用于核\n验原生场景队列与按键路由。",
    "Start or pause demo.wlm scene rendering\nto verify native display queue and input\nrouting.")

V060_HELP(DEV_HELLO,
    u"触发 hello.wlm 测试动作并\n累加计数，核验跨模块事件投\n递与异步刷新。",
    "Dispatch an activate event to hello.wlm\nand increment its press counter.")

V060_HELP(DEV_ZSP,
    u"显示后台主体目录加载器当前\n运行状态，按 OK 强制刷新当\n前调试页计数。",
    "Shows background ZSP catalog service\nstatus. Press OK to refresh diagnostic\ncounters.")

V060_HELP(DEV_STAT,
    u"只读 2A 实时预览引擎底层诊\n断指标：调用次数、自然命中、\n替换次数、掩码与控制字。",
    "Read-only 2A live preview diagnostics:\ncall count, Neutral hits, overrides,\nreject mask, and observed control word.")
