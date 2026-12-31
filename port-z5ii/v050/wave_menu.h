// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stddef.h>
#ifdef Z5_V052
#include "emulora_2a.h"

/* Both languages, including shared Latin labels, use characters in C120 F2. */
enum { W_AF, W_COLOR, W_SHOOT, W_WIRELESS, W_SYSTEM, W_SAFE, W_ABOUT,
#ifdef Z5_DEV
       W_DEV,
#endif
       W_HOME_COUNT, W_BACK=255 };
static inline const char *wave_home(bool zh,unsigned page) {
    static const char *const names[][W_HOME_COUNT]={
#ifdef Z5_V060
        {"Subject Detection","Emulora (SpektraFilm)","Viewfinder and Display","Wireless Transfer",
#else
        {"AF Detection","Emulora (Spektra)","Viewfinder and Display","Wireless (WebDrop)",
#endif
         "Controls and System","Safe Mode","About",
#ifdef Z5_DEV
#ifdef Z5_V060
         "System Diagnostics",
#else
         "Dev and Diagnostics",
#endif
#endif
        },
#ifdef Z5_V060
        {"主体识别","Emulora (SpektraFilm)","取景与画面","无线快传",
#else
        {"主体识别 (FurryKON AF)","Emulora (Spektra)","取景与画面","无线快传 (WebDrop)",
#endif
         "操控与系统","安全模式","关于",
#ifdef Z5_DEV
#ifdef Z5_V060
         "系统诊断",
#else
         "开发与测试",
#endif
#endif
        }
    };
    return page<W_HOME_COUNT ? names[zh][page]:"";
}
static inline unsigned wave_rows(unsigned page) {
    /* Includes Back, excludes transient status (painted in place). */
#ifdef Z5_V060
    static const uint8_t rows[W_HOME_COUNT]={
        14, /* W_AF: slots 0..8, status, BH-02d pill, Wolf Icon pill, BHP1, Back */
        10, /* W_COLOR: Preview, Stock, Strength, Tone, Warmth, PC Entry, Hide C20, Shortcut, Wind, Back */
        6,  /* W_SHOOT: Batt HUD, Focal HUD, Grid9, LongExp, FocusBox, Back */
        9,  /* W_WIRELESS: Power pill, QR, P2F pill, RAW pill, Mode, Status, Progress, Stop, Back */
        5,  /* W_SYSTEM: QWERTY, USB-C, HL Meter, Fn3, Back */
        0,  /* W_SAFE: direct W_PILL toggle on Home */
        6,  /* W_ABOUT: 5 info lines + Back */
#ifdef Z5_DEV
        28, /* Pool, AF, BHP1, 2A, HUD, AT, 13 wind samples + Back */
#endif
    };
#else
    static const uint8_t rows[W_HOME_COUNT]={
        14, /* W_AF: slots 0..8, status, BH-02d pill, Wolf Icon pill, BHP1, Back */
        8,  /* W_COLOR: Preview, Stock, Strength, Tone, Warmth, Bind, Hide Creative, Back */
        3,  /* W_SHOOT: Guides, Battery % HUD pill, Back */
        9,  /* W_WIRELESS: Power pill, QR, P2F pill, RAW pill, Mode, Status, Progress, Stop, Back */
        2,  /* W_SYSTEM: PC English Input pill, Back */
        0,  /* W_SAFE: direct W_PILL toggle on Home */
        6,  /* W_ABOUT: 5 info lines + Back */
#ifdef Z5_DEV
        9,  /* W_DEV: Demo, Hello, ZSP status, 5 stats + Back */
#endif
    };
#endif
    return page<W_HOME_COUNT ? rows[page]:0;
}
static inline unsigned wave_action(unsigned page,unsigned row) {
#ifdef Z5_V060
    static const uint8_t film[]={
        UX_ACT_PREVIEW,UX_ACT_RECIPE,UX_ACT_STRENGTH,UX_ACT_TONE,UX_ACT_WARMTH,
        UX_ACT_PC_ENTRY,UX_ACT_HIDE,UX_ACT_SHORTCUT,UX_ACT_WIND
    };
    static const uint8_t shoot[]={
        UX_ACT_BATT_HUD,UX_ACT_FOCAL_HUD,UX_ACT_GRID9,UX_ACT_LONGEXP,UX_ACT_FOCUSBOX
    };
    static const uint8_t sys[]={
        UX_ACT_KEYS,UX_ACT_USBC,UX_ACT_HL_METER,UX_ACT_FN3
    };
    if (page==W_COLOR && row<sizeof film) return film[row];
    if (page==W_SHOOT && row<sizeof shoot) return shoot[row];
    if (page==W_SYSTEM && row<sizeof sys) return sys[row];
    return W_BACK;
#else
    static const uint8_t film[]={UX_ACT_PREVIEW,UX_ACT_RECIPE,UX_ACT_STRENGTH,
        UX_ACT_TONE,UX_ACT_WARMTH,UX_ACT_BIND,UX_ACT_HIDE};
    if (page==W_COLOR && row<sizeof film) return film[row];
    if (page==W_SHOOT && row==0) return UX_ACT_GUIDES;
    if (page==W_SHOOT && row==1) return UX_ACT_BATT_HUD;
    if (page==W_SYSTEM && !row) return UX_ACT_KEYS;
    return W_BACK;
#endif
}
static inline bool wave_action_is_pill(unsigned action) {
#ifdef Z5_V060
    return action<=UX_ACT_PREVIEW || action==UX_ACT_BATT_HUD || action==UX_ACT_FOCAL_HUD ||
           action==UX_ACT_GRID9 || action==UX_ACT_USBC || action==UX_ACT_FN3 || action==UX_ACT_SHORTCUT;
#else
    return action<=UX_ACT_PREVIEW || action==UX_ACT_BATT_HUD;
#endif
}
static inline const char *wave_control(bool zh,unsigned action) {
#ifdef Z5_V060
    static const char *const controls[][UX_ACTIONS]={
        {"PC English Input","Hide Creative 20","Live Film Preview","Film Stock",
         "Strength","Tone / Fade","Warmth","Bind Mode","Battery % HUD",
         "Picture Control Entry",
         "Focal Length HUD","Native 9-Grid","Long-Exp Cursor","Focus Box Color",
         "USB-C Playback Unlock","Highlight Metering","Fn1+Fn2 -> Fn3","Shortcut PC -> Film","Film Wind",""},
        {"PC 英文输入","隐藏创意校准","实时色彩预览","色彩配方",
         "效果强度","影调与淡色","色温调整","应用到","取景电量 %",
         "优化校准入口",
         "取景焦距显示","原厂 9 档网格","长曝光游标样式","对焦框配色",
         "USB-C 回放解锁","高亮测光微调","Fn1+Fn2 模拟 Fn3","快捷校准替换为胶片","过片音",""}
    };
#else
    static const char *const controls[][UX_ACTIONS]={
        {"PC English Input","Hide Creative 20","Film Preview","Guides","Film Stock",
         "Strength","Tone / Fade","Warmth","Bind Mode","Battery % HUD"},
        {"PC 英文输入","隐藏创意校准","实时模拟预览","构图参考线","色彩配方",
         "效果强度","影调与淡色","色温调整","应用到","取景电量 %"}
    };
#endif
    return action<UX_ACTIONS ? controls[zh][action]:"";
}
static inline const char *wave_value(bool zh,unsigned action,unsigned mode,
                                     EmuOptions v,const char *name) {
#ifdef Z5_V060
    (void)mode;
#else
    static const char *const guide[][4]={
        {"Off","2.39:1","65:24","0.618"},{"关","2.39:1","65:24","0.618"}};
#endif
    static const char *const levels[6]={"100%","80%","60%","40%","20%","0%"};
    static const char *const tone[][4]={
        {"Normal","Fade","Soft","High"},
        {"标准","柔和淡色","低对比","高对比"}};
    static const char *const warmth[][5]={
        {"0","Warm +1","Warm +2","Cool -1","Cool -2"},
        {"标准 0","暖调 +1","暖调 +2","冷调 -1","冷调 -2"}};
    switch (action) {
#ifndef Z5_V060
    case UX_ACT_GUIDES: return guide[zh][(mode&UX_GUIDE_MASK)/UX_GUIDE];
#endif
    case UX_ACT_RECIPE: return name ? name:(zh ? "无":"None");
    case UX_ACT_STRENGTH: return levels[v.step];
    case UX_ACT_TONE: return tone[zh][v.tone];
    case UX_ACT_WARMTH: return warmth[zh][v.warmth];
    case UX_ACT_BIND: return v.bind ? "C1-C9":(zh ? "自然":"Neutral");
    default: return NULL;
    }
}
static inline const char *wave_readonly(bool zh,unsigned page,unsigned row) {
    static const char *const about[][5]={
#ifdef Z5_V060
        {"Konestra Z5II v0.7.0","Fenestra Open Camera Base","Emulora (SpektraFilm)",
         "Open Source Non-Profit","github.com/ye602a/Konestra-Z5II"},
        {"Konestra Z5II v0.7.0","Fenestra 开放相机扩展","Emulora (SpektraFilm)",
         "开源项目 / 共享共建","github.com/ye602a/Konestra-Z5II"}
#else
        {"Konestra Z5II v0.5.3 M1","Fenestra Open Camera Base","FurryKON / Emulora (Spektra)",
         "Open Source Non-Profit","github.com/ye602a/Konestra-Z5II"},
        {"Konestra Z5II v0.5.3 M1","Fenestra 开放相机扩展","FurryKON / Emulora (Spektra)",
         "开源项目 / 共享共建","github.com/ye602a/Konestra-Z5II"}
#endif
    };
    return page==W_ABOUT && row<5 ? about[zh][row]:"";
}
static inline const char *wave_notice(bool zh,bool saving,bool low,bool card,unsigned error) {
    if (saving) return zh ? "保存中...":"Saving...";
    if (low) return zh ? "请检查电量 未保存":"Check battery / Not saved";
    if (card || error==3) return zh ? "请检查存储卡":"Check card";
    if (error==2) return zh ? "未找到配方":"Film stock not found";
    if (error) return zh ? "保存失败":"Save failed";
    return NULL;
}
#else
#include "ux.h"

/* The native submenu marker supplies the chevron. All remaining
 * punctuation is ASCII, including separators in the two credit pages. */
enum { W_AF, W_COLOR, W_SHOOT, W_SYSTEM, W_SAFE, W_ABOUT,
#ifdef Z5_DEV
       W_DEV,
#endif
       W_HOME_COUNT, W_BACK=255 };
static inline const char *wave_home(bool zh,unsigned page,unsigned safe) {
    static const char *const names[][W_HOME_COUNT]={
        {"Subject AF","Emulora (Spektra)","Shooting & Display","Controls & System",
         "Safe Mode OFF","About",
#ifdef Z5_DEV
         "Dev & Diagnostics",
#endif
        },
        {"主体识别","Emulora (Spektra)","拍摄与画面","操控与系统",
         "安全模式 关","关于",
#ifdef Z5_DEV
         "开发与测试",
#endif
        }
    };
    if (page==W_SAFE && safe) return zh ? "安全模式 开":"Safe Mode ON";
    return page<W_HOME_COUNT ? names[zh][page]:"";
}
static inline unsigned wave_rows(unsigned page) {
    /* Includes Back, excludes transient status (painted in place). */
    static const uint8_t rows[W_HOME_COUNT]={
        11,
        4,4,2,0,6,
#ifdef Z5_DEV
        9,
#endif
    };
    return page<W_HOME_COUNT ? rows[page]:0;
}
static inline unsigned wave_action(unsigned page,unsigned row) {
    if (page==W_SHOOT && row<3) return 3-row;
    if (page==W_SYSTEM && !row) return 0;
    return W_BACK;
}
static inline const char *wave_toggle(bool zh,unsigned action,unsigned mode) {
    static const char *const controls[][3][2]={
        {{"QWERTY Input OFF","QWERTY Input ON"},{"Hide Creative OFF","Hide Creative ON"},
         {"Preview LUT OFF","Preview LUT ON"}},
        {{"PC 英文输入 关","PC 英文输入 开"},{"隐藏创意校准 关","隐藏创意校准 开"},
         {"拍照预览色表 关","拍照预览色表 开"}}
    };
    static const char *const guides[][4]={
        {"Guides OFF","Guides 2.39:1","XPan 65:24","Golden ratio"},
        {"构图参考线 关","构图参考线 2.39:1","宽幅 65:24","0.618 比例"}};
    if (action==3) return guides[zh][(mode&UX_ALL)/UX_GUIDE];
    return action<3 ? controls[zh][action][(mode>>action)&1]:"";
}
static inline const char *wave_readonly(bool zh,unsigned page,unsigned row) {
    static const char *const about[][5]={
        {"Konestra for Z5II v0.5.0","Fenestra Open Camera Base","FurryKON / Emulora (Spektra)",
         "Open Source Non-Profit","github.com/ye602a/Konestra-Z5II"},
        {"Konestra for Z5II v0.5.0","Fenestra 开放相机扩展","FurryKON / Emulora (Spektra)",
         "开源项目 / 共享共建","github.com/ye602a/Konestra-Z5II"}
    };
    if (page==W_ABOUT && row<5) return about[zh][row];
    if (page==W_COLOR && row<3) {
        if (!row) return "Emulora (Spektra)";
        if (row==1) return zh ? "物理色彩 / 后续支持":"Physical color / Coming later";
        return "FurryKON / Konestra";
    }
    return "";
}
static inline const char *wave_notice(bool zh,bool saving,bool low,bool card,unsigned error) {
    if (saving) return zh ? "保存中...":"Saving...";
    if (low) return zh ? "电量低 未保存":"Low battery / Not saved";
    if (card) return zh ? "请检查存储卡":"Check card";
    if (error==2) return zh ? "未找到预览表":"Preview LUT not found";
    if (error==3) return zh ? "请检查存储卡":"Check card";
    if (error) return zh ? "保存失败":"Save failed";
    return NULL;
}
#endif
