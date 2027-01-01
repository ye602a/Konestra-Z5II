/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Complete v0.6.0 bilingual [?] Help bank (immutable UTF-16LE .rodata).
 * Zero Resources RAM overhead: resolved directly by text() from static ROM/PIE.
 * Every note fits Nikon Page 7's 594x348 px help box (<= 8 lines, no scroll needed).
 *
 * Macro: V060_HELP(id, zh_u16, en_u16)
 */

/* Setup Menu Row 0 (Fenestra entry) & shared Back */
V060_HELP(SETUP_ENTRY,
    u"打开 Konestra / Fenestra\n扩展菜单，管理主体识别、\n物理胶片、取景显示、无线\n快传与机身操控。\n拔卡后恢复尼康原厂状态。",
    "Open AF settings, Emulora\nFilm, viewfinder settings,\nWireless Transfer and camera\ncontrols. Removing the card\nrestores stock behavior.")

V060_HELP(BACK,
    u"返回上一级菜单。",
    "Return to the previous menu\npage.")

/* Home Page (ZUI_MAIN) categories */
V060_HELP(HOME_AF,
    u"管理存储卡上的主体识别模型。\n按 OK 选择槽位或设置多眼\n追焦与专属图标。\n原厂侦测类别保持不变。",
    "Select a model from SD slots\n1-8. Set up eye tracking and a\ncustom icon. Other stock AF\nmodes stay available.")

V060_HELP(HOME_COLOR,
    u"Emulora (SpektraFilm)\n选择物理胶片配方，调整取景\n预览、强度、淡色和色温，\n设置优化校准入口。",
    "Emulora (SpektraFilm) Choose a\nfilm stock. Set preview,\nstrength, tone, warmth and the\nPicture Control entry.")

V060_HELP(HOME_SHOOT,
    u"配置取景器与背屏显示增强：\n电量百分比、实时焦距、\n原厂 9 档网格、长曝游标与\n对焦框配色。",
    "Configure viewfinder and LCD\noverlays: battery %, focal\nlength HUD, native 9-grid,\nlong-exposure cursor, and\nfocus box color.")

V060_HELP(HOME_WIRELESS,
    u"无线快传支持扫码网页下载、\nLocalSend 局域网传输和回放\n时按保护键发送照片。",
    "Wireless Transfer lets you\nscan a code for browser\ndownloads, use LocalSend, or\npress Protect during playback\nto send a photo.")

V060_HELP(HOME_SYSTEM,
    u"机身按键与边界扩展：PC 英文\n键盘、USB-C 回放解锁、\n高亮测光微调\n与 Fn1+Fn2 组合快捷键。",
    "Set up PC keyboard input,\nUSB-C playback, highlight\nmetering and the Fn1+Fn2\nshortcut.")

V060_HELP(HOME_SAFE,
    u"开启后在卡上写入 SAFE.FLG，\n下次开机暂停加载所有扩展模\n块并恢复纯原厂运行。\n若升级后出现异常，可随时开\n启应急自救。",
    "Writes SAFE.FLG on the card so\nthe next boot skips all\nextensions and runs pure stock\nfirmware. Use for instant\nrecovery.")

V060_HELP(HOME_ABOUT,
    u"查看 Konestra-Z5II 版本号、\n开放底座与开源社区项目信息。",
    "View Konestra-Z5II version,\nFenestra open base, and\ncommunity links.")

V060_HELP(HOME_DEV,
    u"查看主体服务、取景与实时\n预览的状态。仅开发版显示。",
    "View AF, live view and preview\nstatus. Available in\ndevelopment builds only.")

/* Subpage 0: W_AF (Subject Detection) */
V060_HELP(AF_SLOT0,
    u"切换回尼康原厂默认飞机主体\n模型，不加载存储卡上的第三\n方模型包。",
    "Restore the stock Airplane\nmodel. No SD model pack will\nbe loaded.")

V060_HELP(AF_SLOT_PACK,
    u"选择此槽位中的存储卡主体模\n型 (.ZSP)。\n切换在后台安全完成，仅替换\n当前主体权重，不影响其他原\n厂侦测类别。",
    "Load this .ZSP model from the\nSD card. Only the Airplane\nmodel is replaced. Other stock\nAF modes stay available.")

V060_HELP(AF_SLOT_EMPTY,
    u"此槽位尚未安装模型文件。\n请将 .ZSP 模型包放入卡上\nFENESTRA/SUBJECT 目录，\n再重新开机。",
    "No valid model pack in this\nslot. Copy the .ZSP pack to\nthe SD card in\nFENESTRA/SUBJECT and restart.")

V060_HELP(AF_STATUS,
    u"当前槽位以选中标记为准。\n槽位 0 为默认飞机。\n内存不足时开机不应用模型，\n请关闭其他功能后再试。",
    "The selected slot is the\nactive model. Slot 0 is the\nstock Airplane model. If\nstartup memory is low, the\nsaved model is skipped. Free\nRAM and retry.")

V060_HELP(AF_BH02D,
    u"兽装强化 (BH-02d)\n在多角色或短暂遮挡场景下，\n稳定锁定目标眼部，减少焦点\n在远近主体间频繁跳动。",
    "Use BH-02d eye tracking to\nkeep focus on the same eye\nwhen several faces are visible\nor a face is briefly hidden.")

V060_HELP(AF_ICON,
    u"启用自定义兽装主体图标，在\n取景画面与主体侦测选项中替\n代原厂飞机图标。\n纯内存替换，拔卡即恢复原厂\n图标。",
    "Replace the stock Airplane\nicon with the custom\nWolf/Furry icon in Live View\nand menus. RAM-only. Card\nremoval restores stock.")

V060_HELP(AF_BHP1,
    u"只读诊断计数：显示 BH-02d\n运行状态、进入次数 (E)、发\n布次数 (P) 与保持次数 (H)。",
    "Read-only telemetry showing\nBH-02d active flag, entry (E),\npublish (P), and hold (H)\nframe counters.")

/* Subpage 1: W_COLOR (Full Emulora / SpektraFilm) */
V060_HELP(COLOR_PREVIEW,
    u"在拍照取景与直出成片中实时\n启用 Emulora 物理胶片色彩。\n关闭后立即全量还原原厂色彩\n矩阵与曲线，零残留。",
    "Enable real-time Emulora film\ncolor in Live View and JPEG\noutput. Turn it off to restore\nboth native color banks.")

V060_HELP(COLOR_STOCK,
    u"轮换存储卡\nFENESTRA/EMULORA 目录中的\n.2A 胶片配方（最多 32 款）。\n配方由桌面端全光谱拟合\n生成，按 OK 切换下一款。",
    "Cycle .2A film recipes scanned\nfrom FENESTRA/EMULORA (up to\n32). Fitted offline by desktop\nfull-spectrum film modeling.")

V060_HELP(COLOR_STRENGTH,
    u"调整当前胶片色彩混合强度（\n0% 至 100%）。\n设为 0% 时完全直通原厂色彩，\n不改变任何暗部或高光节点。",
    "Blend film look strength from\n0% to 100% against stock\ncolor. At 0%, native curves\npass through untouched.")

V060_HELP(COLOR_TONE,
    u"微调胶片影调与暗部褪色风格：\n标准、柔和淡色（微提黑位）、\n低对比或高对比，实时同步到\n取景画面。",
    "Set film tone to Normal, Fade,\nSoft or High contrast. Live\nView shows the change as you\nselect it.")

V060_HELP(COLOR_WARMTH,
    u"按 -2 至 +2 档调整中灰与高\n光的冷暖倾向，不改动相机原\n厂白平衡设定。",
    "Shift midtone/highlight color\nwarmth from Cool -2 to Warm +2\nwithout altering the White\nBalance setting.")

V060_HELP(COLOR_PC_ENTRY,
    u"全局生效：所有优化校准。\n仅自然：只在自然模式下生效。\nC1-C9 可按槽匹配\nC01-C09 配方。",
    "All PCs applies to every\nPicture Control. Neutral only\ngrades Neutral. C1-C9 binds\ncustom slots to recipes\nC01-C09.")

V060_HELP(COLOR_WIND,
    u"记录快门信号时间。\n检查 WAV 时读取并校验音频。\n测试版无声，原有声音不变。",
    "Log shutter signal times.\nCheck WAV validates the SD\nfile. Silent test. Stock audio\nunchanged.")
V060_HELP(COLOR_HIDE_C20,
    u"隐藏尼康菜单与 i 菜单中 20\n个预设创意优化校准，缩短滚\n动列表，方便快速切换常用与\n自定义配方。不修改已拍照片。",
    "Hide the 20 preset Creative\nPicture Controls from menus\nand i-menu for faster\nbrowsing. Non-destructive and\nreverts on card removal.")

V060_HELP(COLOR_SHORTCUT,
    u"用优化校准按钮或 i 菜单选择\nEmulora 物理胶片。上下选项，\n左右调整，OK 保存，半按取消。\n选择原厂优化校准可使用原菜单。",
    "Open Emulora with the Picture\nControl button or i menu.\nUp/down selects a row.\nLeft/right changes it. OK\nsaves. Half press cancels.\nSelect Stock Picture Controls\nto use the native strip.")

/* Subpage 2: W_SHOOT (Viewfinder & Display) */
V060_HELP(SHOOT_BATT,
    u"在拍照取景画面角落叠加 1%\n精准电池电量数字百分比（外\n接供电时同步标示）。\n默认关闭，不占用录像或回放\n画面。",
    "Show exact 1% battery\npercentage HUD in Live View\n(with EXT indicator on\nUSB-PD). Off by default.\nClears outside Live View.")

V060_HELP(SHOOT_FOCAL,
    u"在取景与视频待机画面实时显\n示当前镜头精确焦距（mm），\n便于变焦构图与定焦复现。\n转接无触点镜头时不显示。",
    "Display real-time lens focal\nlength (mm) in Live View and\nvideo standby. Hidden\nautomatically on unchipped\nmanual lenses.")

V060_HELP(SHOOT_GRID9,
    u"解锁尼康原厂自定义设定 d16\n/ g17 全部9 档构图网格（纯\nRAM 扩展，零写固件）。\n开启后直接前往原厂网格菜单\n选用。",
    "Unlock all 9 native Nikon\nframing grids in Custom\nSettings d16 / g17 (RAM-only,\nzero NVRAM writes). Select\nyour grid directly in the\ncamera menu.")

V060_HELP(SHOOT_LONGEXP,
    u"长曝光黑屏期间居中显示矢量\n大字倒计时：2B 为暗房/星野\n精密滚动游标，2C 为极简纯黑\n大字（光污染降低 85% 以上）。",
    "Show crisp vector countdown\nduring black long exposures:\n2B Darkroom/Astro cursor or 2C\nminimal black digits (>85%\nless stray light). Frees RAM\non finish.")

V060_HELP(SHOOT_FOCUSBOX,
    u"自定义空闲单点对焦框的高对\n比配色：纯白配细黑边或高亮\n青色，在红妆、晚霞与暗光霓\n虹背景下更清晰易辨。",
    "Change idle AF focus box color\nto high-contrast White (black\noutline) or Cyan for clear\nvisibility against red, neon,\nor sunset scenes.")

/* Subpage 3: W_WIRELESS (Wireless Transfer) */
V060_HELP(WD_POWER,
    u"启动时自动开启 Wi-Fi。已开启的\n连接会保留。停止后关闭本次创\n建的热点。",
    "Automatically enables Wi-Fi on\nstart. Keeps an existing\nconnection. Stops the created\nhotspot on exit.")

V060_HELP(WD_QR,
    u"在背屏显示暗房窄边配对二维\n码：手机扫码即可用浏览器免\n装 App 拉取原图。\n无线服务未就绪时此项自动变\n灰。",
    "Scan the code on the LCD with\na phone to download photos in\na browser. Start Wireless\nTransfer first.")

V060_HELP(WD_P2F,
    u"开启保护即飞后，在回放界面\n按机身保护键（钥匙键）即可\n将当前照片自动加入后台静默\n传输队列，不修改原始照片文\n件。",
    "Press Protect during playback\nto send the photo in the\nbackground. The file on the\ncard stays unchanged.")

V060_HELP(WD_RAW,
    u"在 RAW+JPG 双格式拍摄时优先\n传输原始.NEF 文件；关闭则优\n先传体积更小的 JPG以获得更\n快直出传图速度。",
    "Prefer sending .NEF RAW when\nshooting RAW+JPG pairs. Turn\nOFF to send faster JPG\npreviews instead.")

V060_HELP(WD_MODE,
    u"切换传输连接策略：自动（优\n先 LocalSend局域网，无设备\n时转扫码）、仅扫码网页或捕\n获门户模式。",
    "Auto tries LocalSend first,\nthen uses browser transfer.\nOther modes include browser or\nportal mode.")

V060_HELP(WD_STATUS,
    u"只读状态栏：显示无线服务地\n址、端口、热点名或发现的\nLocalSend 接收端名称。\n发现设备时按 OK 可推送照片。",
    "Live status: shows IP:port, AP\nSSID, or discovered LocalSend\npeer name. Press OK when a\npeer is shown to push.")

V060_HELP(WD_PROGRESS,
    u"只读进度栏：显示当前传输文\n件名、已发送字节数、配对\nPIN 码或保护即飞队列统计。",
    "Read-only progress: current\nfilename, bytes sent, pairing\nPIN, or Protect-to-Fly\npending/sent counts.")

V060_HELP(WD_STOP,
    u"立即停止无线快传后台服务并\n清除二维码覆盖层。服务已待\n机时此项自动变灰。",
    "Stop Transfer closes the\non-screen code and stops\nWireless Transfer. Disabled\nwhile idle.")

/* Subpage 4: W_SYSTEM (Controls & System) */
V060_HELP(SYS_QWERTY,
    u"将机身文字输入键盘从原厂\nABC 顺序切换为标准电脑\nQWERTY 英文布局，输入文件名、\n版权信息与 Wi-Fi 密码更顺手。",
    "Use a PC keyboard layout\ninstead of ABC for copyright,\nfile names and Wi-Fi.")

V060_HELP(SYS_USBC,
    u"连接 USB-C 电脑或供电线时解\n除机身回放与菜单操作锁定，\n支持边供电或联机边审片与调\n参。不影响标准 MTP 文件传输。",
    "Unlock camera playback and\nmenus while connected over\nUSB-C to a PC or power supply.\nStandard MTP transfers\ncontinue to work normally.")

V060_HELP(SYS_HL_METER,
    u"将尼康高亮重点测光基准微调\n范围从原厂±1 EV 扩展至 ±2\nEV（0.5 EV 步进）。\n保护高光不溢出时可更灵活控\n制整体亮度。",
    "Set highlight-weighted\nmetering in 0.5 EV steps. The\nrange expands from +/-1 EV to\n+/-2 EV.")

V060_HELP(SYS_FN3,
    u"为没有独立 Fn3 实体键的\nZ5II 补齐组合键：同时按下\nFn1+Fn2 触发虚拟 Fn3 功能，\n单按原功能不变，双键全松后\n可再次触发。",
    "Pressing Fn1+Fn2 together\ntriggers virtual Fn3 on Z5II.\nSingle presses keep their\nnormal roles. Release both\nbuttons before the next chord.")

/* Subpage 5: W_ABOUT */
V060_HELP(ABOUT_VER,
    u"当前运行的 Konestra-Z5II\n扩展版本号。\n插卡加载至内存运行，拔卡即\n回原厂固件。",
    "Active Konestra-Z5II build\nversion. Runs from SD card in\nRAM. Card removal restores\nstock firmware.")

V060_HELP(ABOUT_BASE,
    u"基于 Fenestra 开放式相机插\n件底座构建，遵循标准原生菜\n单与低电量写卡保护契约。",
    "Built on the Fenestra open\ncamera base with native Nikon\nUI widgets and >10% battery\nwrite-guard protection.")

V060_HELP(ABOUT_MODULES,
    u"主体识别、无线快传与\nEmulora (SpektraFilm)\n物理胶片。",
    "Includes SD-based AF models,\nEmulora (SpektraFilm) and\nWireless Transfer.")

V060_HELP(ABOUT_LICENSE,
    u"纯洁净室开源非盈利项目，不\n含任何厂商固件字节或密钥，\n由摄影师社区共享共建。",
    "Non-profit, open-source camera\ntools built with the camera\ncommunity.")

V060_HELP(ABOUT_REPO,
    u"项目公开源码与使用文档主页：\ngithub.com/ye602a/Konestra-Z5II",
    "Public source code and\ndocumentation:\ngithub.com/ye602a/Konestra-Z5II")

/* Subpage 6: W_DEV (Dev build only) */
V060_HELP(DEV_POOL,
    u"显示当前 Pool 0 可用空间。\n按 OK 更新。",
    "Shows free bytes in Pool 0.\nPress OK to refresh.")

V060_HELP(DEV_HUD,
    u"查看取景画面、显示位置、\n显示次数与最后错误。",
    "Shows live page, surface, last\nerror, alpha collisions and\npaint count.")

V060_HELP(DEV_ZSP,
    u"当前主体、结果、选项、\n可用空间和 BHP1 次数。",
    "Shows AF slot, result, options,\nlow water and BHP1 counts.")

V060_HELP(DEV_STAT,
    u"只读 2A 诊断：取景与拍照\n的替换次数、最后错误掩码与\n原始控制字。",
    "Read-only 2A live preview\ndiagnostics: Live View and\nstill overrides, last error\nmask and native control word.")

V060_HELP(DEV_AT,
    u"只读检查起点与最后一页。\nR 和 W 表示读写权限，\n后两项是属性与物理页号。\n不读写目标内存。",
    "First and last page\ntranslations. R and W show\npermissions, followed by\nattribute and physical page\nnumber. No data is read or\nwritten there.")
