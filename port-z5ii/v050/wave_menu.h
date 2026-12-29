// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stddef.h>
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
#ifdef Z5_V052
        14,
#else
        11,
#endif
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
#ifdef Z5_V052
    if (page==W_ABOUT && !row) return "Konestra Z5II v0.5.2 FurryKON";
#endif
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
