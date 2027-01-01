// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* QEMU-only anonymous test fixture for Konestra-Z5II v0.6.0 real P0+LI E2E.
 * Never packaged into .zplugin or SD runtimes.
 *
 * V60_MODE == 1: UI + Chinese CJK + Native [?] Page 7 Help + SLOT(7) Hot-Eject guard
 * V60_MODE == 2: AF ZSP2 (V4.1_B) -> early S05_C online switch
 * V60_MODE == 7: cold S05_C -> steady-state S01 online switch -> Hot-Eject
 * V60_MODE == 3: Cold-reboot verification after ZCFG saved AF.CFG (slot 1)
 * V60_MODE == 8: real Pool 0 pressure during AF cold start, no result injection
 * V60_MODE == 9: Dev handoff card, no menu actions, SysC 27 after observation
 * V60_MODE == 4: Dev cold-boot + Chinese CJK (no eject; UI survey only)
 */
#include <stdint.h>
#include <stdatomic.h>

#define Z5_DYNAMIC 1
#include "../port-z5ii/z5_power_status.h"

#define STR_(x) #x
#define STR(x) STR_(x)

__asm__(
".text\n"
"b fixture\n"
"mov w16,#0x7d5a\n"
"cmp w1,w16\n"
"b.ne 1f\n"
"mov w0,w16\n"
"ret\n"
"1: .inst " STR(STOCK) "\n"
"mov x16,#0xd008\nmovk x16,#0x401f,lsl #16\nbr x16\n");

static bool battery_stub(const Z5PowerCache *c, Z5PowerSnapshotV1 *s, Z5External *ext) {
    (void)c;
    s->abi = 1;
    s->bytes = sizeof *s;
    s->valid = 1;
    s->active_slot = 0;
    s->grip_attached = 0;
    s->battery_status = Z5_BATT_OK;
    s->slot[0].valid = 1;
    s->slot[0].charge_pct = 85;
    ext->known = true;
    ext->active = false;
    return true;
}

static void sleep_ms(unsigned ms) {
    ((void (*)(unsigned))0x40187b18)(ms);
}

static uintptr_t cur_page(void) {
    return ((uintptr_t (*)(void))0x403e6fcc)();
}

static unsigned send_eject_27(uintptr_t control) {
    unsigned msg[32];
    for (unsigned j = 0; j < 32; j++) ((volatile unsigned *)msg)[j] = 0;
    msg[8] = 27u;
    msg[10] = *(const volatile unsigned *)(control + 0x6a0);
    typedef uint64_t (*Dispatch)(void *, unsigned);
    return (unsigned)((Dispatch)0x40d63c94)(msg, 0x7d5a);
}

void fixture(void) {
    const uintptr_t control = 0x401ff000;
    uintptr_t alias = *(const volatile uintptr_t *)(control + 40);
    _Atomic unsigned *mail = (_Atomic unsigned *)(alias + 0x7c0);

    for (unsigned i = 0; i < 8000; i++) {
        if (*(volatile unsigned *)(control + 4) != 42) break;
        uintptr_t guard = *(const volatile uintptr_t *)(control + 0x6b0);
#ifdef INITIAL_RX
        if (guard) ((void (*)(void))INITIAL_RX)();
#endif
        if (guard && *(const volatile unsigned *)(guard + READY_DELTA)) {
            /* Supply 85% battery reader (QEMU has no I2C battery) keeping floor=11 intact */
            *(volatile uintptr_t *)(guard + POWER_DELTA + 8) = (uintptr_t)battery_stub;

#if V60_MODE == 1 || V60_MODE == 4 || V60_MODE == 5 || V60_MODE == 6 || V60_MODE == 8
#if V60_MODE == 8
            uintptr_t pad=*(const volatile uintptr_t *)(alias+0x920);
            if (pad) {
                ((void (*)(uintptr_t))0x40d316cc)(pad);
                *(volatile unsigned *)(alias+0x918)=1;
            }
#endif
            /* Switch stock language property to Simplified Chinese (26 -> language 8) */
            unsigned lang_ok = ((unsigned (*)(unsigned, unsigned))0x403f8d48)(0x02001b00, 26);
            if (lang_ok == 1) ((void (*)(void))0x403fb0e4)();
            atomic_store(mail + 1, lang_ok);
#if V60_MODE == 4 || V60_MODE == 5 || V60_MODE == 6 || V60_MODE == 8
            const volatile unsigned *log=(const volatile unsigned *)(guard+AF_LOG);
            uintptr_t owner=*(const volatile uintptr_t *)(control+0x780);
            const volatile unsigned *diag=(const volatile unsigned *)(owner+0x3880);
            volatile unsigned *s1=(volatile unsigned *)(alias+0x980);
            s1[0]=log[1]; s1[1]=log[3]; s1[2]=diag[41]; s1[3]=log[7];
            atomic_store(mail, 1u);
#ifdef FILM_UI_DELTA
            /* Observe the real stock escape and its native close. Post the
             * physical PC switch through PostSw, never call a PORT handler. */
            const volatile unsigned *ui=(const volatile unsigned *)(guard+FILM_UI_DELTA);
            unsigned stock_seen=0;
            for (unsigned t=0;t<8000;t++) {
                unsigned native=*(const volatile unsigned *)0xa0346cb20ull;
                if (native==1) stock_seen=1;
                if (stock_seen==1 && !native && !*(const volatile unsigned *)0xa0345fe58ull) {
                    stock_seen=2;
                    sleep_ms(500);
                    typedef unsigned (*Post)(unsigned *,unsigned *,void *,void *,unsigned);
                    unsigned on[4]={0,0x800,0,0},off[4]={0x200,0,0,0};
                    unsigned rc=((Post)0x403f1e18)(on,off,0,0,0);
                    uintptr_t flag=((uintptr_t (*)(void))0x403e6b9c)();
                    if (flag) ((void (*)(uintptr_t,unsigned))0x403e6c68)(flag,0x00800002);
                    atomic_store(mail+2,rc ? 1:2);
                }
                if (stock_seen==2 && ui[1] && ui[2]==5) {
                    atomic_store(mail+3,ui[1]);
                    unsigned rc=send_eject_27(control);
                    atomic_store(mail+4,rc);
                    atomic_store(mail,rc==0x7d5a ? 27:99);
                    break;
                }
                sleep_ms(25);
            }
#endif
#ifndef V60_F2_HELP
            break;
#endif
#endif
#if V60_MODE == 1 || defined(V60_F2_HELP)
            /* Wait for host mcu-keys navigation to toggle USB-C ON (gate+0x10==1)
             * and move cursor to W_SYSTEM row 2 ("亮部重点测光补偿") inside Page 1588. */
            const uintptr_t page_hello = 0xa028f9fc0ull + 96u * 1588u;
            const uintptr_t page_help  = 0xa028f9fc0ull + 96u * 7u;
            const uintptr_t slim_va    = guard + SLIM_DELTA;

            unsigned armed_help = 0;
            for (unsigned t = 0; t < 4000; t++) {
                uintptr_t gate = *(const volatile uintptr_t *)(control + 0x7a0);
                if (gate && *(const volatile uint32_t *)(gate + 0x10) == 1u &&
                    cur_page() == page_hello &&
                    (*(const volatile uint32_t *)(page_hello + 48) >> 16) == 2u) {
                    /* Give host time to capture W_SYSTEM screenshot before posting '?' key */
                    sleep_ms(1400);
                    /* Inject genuine Nikon Z5II physical '?' (Zoom-Out / Thumbnail) button:
                     * SW1 bit 2 = 0x00000004 -> table 0x429a7d4c maps 0x4 -> key 0x1a
                     * -> 0x403eae44(0x1a) == 0x02dc (Z5_C120_EV_HELP)!
                     * Keep ID_SW0_MAIN (0x200) ON in sw_off just like 0x403923a0 (0x429a2aa0)! */
                    typedef uint32_t (*PostSwFn)(const uint32_t *, const uint32_t *, void *, void *, uint32_t);
                    PostSwFn post_sw = (PostSwFn)0x403f1e18;
                    uint32_t sw_on[4]  = { 0u, 0x00000004u, 0u, 0u }; /* ID_SW1_THUMBNAIL ('?') */
                    uint32_t sw_off[4] = { 0x00000200u, 0u, 0u, 0u }; /* ID_SW0_MAIN power ON */
                    unsigned pq = post_sw(sw_on, sw_off, (void *)0, (void *)0, 0u);
                    uintptr_t flag = ((uintptr_t (*)(void))0x403e6b9c)();
                    if (flag) (void)((unsigned (*)(uintptr_t, unsigned))0x403e6c68)(flag, 0x00800002u);
                    atomic_store(mail + 2, pq ? 1u : 2u);
                    armed_help = 1;
                    break;
                }
                sleep_ms(40);
            }
            if (armed_help) {
                /* Wait for Nikon's genuine Page 7 [?] Help Popup to open */
                unsigned opened = 0;
                for (unsigned t = 0; t < 300; t++) {
                    if (cur_page() == page_help) { opened = 1; break; }
                    sleep_ms(40);
                }
                atomic_store(mail + 3, opened);
#ifdef V60_F2_HELP
                break; /* Host records the F2 popup. Mode 1 owns eject coverage. */
#endif
                if (opened) {
                    /* Hold Page 7 open so host captures crisp 960x640 LCD screenshot */
                    sleep_ms(5000);
                    /* Now fire Hot Card Eject (SysC 27) WHILE Page 7 is STILL OPEN! */
                    unsigned rc = send_eject_27(control);
                    sleep_ms(700);
                    /* Verify v050_dormant() BLOCKED unpublish while Page 7 is open! */
                    atomic_store(mail + 4, cur_page() == page_help ? 1u : 0u);
                    atomic_store(mail + 5, *(const volatile unsigned *)(slim_va + 56)); /* menu_down */
                    atomic_store(mail + 6, *(const volatile unsigned *)(slim_va + 8));  /* stopped */
                    atomic_store(mail + 7, rc);
                    atomic_store(mail, 27u);
                } else {
                    atomic_store(mail, 98u);
                }
            } else {
                atomic_store(mail, 97u);
            }
            break;
#endif

#elif V60_MODE == 2 || V60_MODE == 7
            {
                const volatile unsigned *log = (const volatile unsigned *)(guard + AF_LOG);
                typedef _Bool (*Snapshot)(void *, unsigned);
                Snapshot snap = *(Snapshot volatile *)(control + 0x790);
                uintptr_t owner = *(const volatile uintptr_t *)(control + 0x780);
                const volatile unsigned *diag = (const volatile unsigned *)(owner + 0x3880);
                volatile unsigned *s1 = (volatile unsigned *)(alias + 0x980);
                volatile unsigned *s2 = (volatile unsigned *)(alias + 0x9a0);
                volatile unsigned *s3 = (volatile unsigned *)(alias + 0x9c0);
                unsigned wire[34];

#if V60_MODE == 2
                /* Stage 1: Cold boot auto-activates S01 (V4.1_B ZSP2) */
                for (unsigned j = 0; j < 500 && (log[1] != 1 || log[2]); j++) sleep_ms(10);
                s1[0] = log[1]; s1[1] = log[3];
                s1[2] = *(const volatile unsigned *)0xa013cc020ull;
                s1[3] = *(const volatile unsigned *)0xa013cc028ull;
                s1[4] = diag[41];
                s1[5] = snap(wire, 0x42485031) ? wire[3] : 99u;
                s1[6] = log[7];
                s1[7] = *(const volatile uintptr_t *)(control + 0x7b0) ? 1u : 0u;

                /* Stage 2: Early live switch S01 -> S02 (S05_C ZSB1 straight-barrel) */
                if (((_Bool (*)(unsigned))(guard + SELECT_DELTA))(2)) {
                    for (unsigned j = 0; j < 700 && (log[2] || (log[1] != 2 && !log[3])); j++)
                        sleep_ms(15);
                }
                s2[0]=log[1]; s2[1]=log[3]; s2[2]=log[6]; s2[3]=log[7]; s2[4]=diag[41];
                atomic_store(mail,2u);
#else
                /* Same exFAT volume, now booted from the deferred S02 intent. */
                for (unsigned j = 0; j < 500 && (log[1] != 2 || log[2]); j++) sleep_ms(10);
                unsigned pay_len = *(const volatile unsigned *)0xa013cc020ull;
                unsigned tot_len = *(const volatile unsigned *)0xa013cc028ull;
                unsigned tail_bad = 0, hdr_ok = 1;
                if (tot_len >= 0xb0u + pay_len && tot_len <= 0x178280u) {
                    const volatile uint8_t *nc = (const volatile uint8_t *)0xa013cc000ull;
                    const uint8_t *rom = (const uint8_t *)0x425f0000ull;
                    for (unsigned k = 0xb0u + pay_len; k < tot_len; k++) if (nc[k]) tail_bad++;
                    for (unsigned k = 0; k < 0xb0u; k++) {
                        if ((k >= 0x20u && k < 0x24u) || (k >= 0x28u && k < 0x2cu)) continue;
                        if (nc[k] != rom[k]) hdr_ok = 0;
                    }
                } else hdr_ok = 0;
                s2[0] = log[1]; s2[1] = log[3];
                s2[2] = pay_len; s2[3] = tot_len;
                s2[4] = diag[41];
                s2[5] = snap(wire, 0x42485031) ? wire[3] : 99u;
                s2[6] = tail_bad; s2[7] = hdr_ok;

                /* Allow C120 shell to settle (Pool 0 drops below ~9.05 MiB) */
                sleep_ms(17000);

                /* Stage 3: steady-state switch S02 -> S01, saving AF.CFG */
                if (((_Bool (*)(unsigned))(guard + SELECT_DELTA))(1)) {
                    for (unsigned j = 0; j < 400 && log[2]; j++) sleep_ms(15);
                }
                s3[0] = log[1]; s3[1] = log[3];
                s3[2] = *(const volatile unsigned *)0xa013cc020ull;
                s3[3] = *(const volatile unsigned *)0xa013cc028ull;
                s3[4] = diag[41];
                s3[5] = log[7];
                s3[6] = log[6]; /* saves counter */

                /* Stage 4: Hot Card Eject (SysC 27) -> exact Stock ROM restore */
                unsigned rc = send_eject_27(control);
                atomic_store(mail + 1, rc);
                atomic_store(mail, rc == 0x7d5a ? 27u : 99u);
#endif
            }
            break;

#elif V60_MODE == 10
            /* QEMU lacks a MIPU. Exercise the real post-pack callbacks with
             * disposable DDR jobs, restoring the saved Y pointer tables. */
            sleep_ms(10000);
            const volatile unsigned *log=(const volatile unsigned *)(guard+AF_LOG);
            uintptr_t owner=*(const volatile uintptr_t *)(control+0x780);
            const volatile unsigned *diag=(const volatile unsigned *)(owner+0x3880);
            volatile unsigned *report=(volatile unsigned *)(alias+0x980);
            volatile uintptr_t *v=(volatile uintptr_t *)0xa16480000ull;
            uintptr_t *backup=(uintptr_t *)0xa16482000ull;
            for (unsigned i=0;i<0x800;i++) v[i]=0;
            for (unsigned e=0;e<2;e++) {
                uintptr_t y=0xa03cc1908ull+0xb68*e;
                volatile uintptr_t *job=(volatile uintptr_t *)y;
                for (unsigned i=0;i<0x558/8;i++) { backup[i]=job[i]; job[i]=0; }
                v[0x418/8]=e ? 0:(uintptr_t)(v+256);
                v[0x410/8]=e ? (uintptr_t)(v+256):0;
                for (unsigned i=0;i<6;i++) job[(0x390+16*i)/8]=(uintptr_t)(v+256+i*8);
                for (unsigned i=0;i<3;i++) job[(0x3f8+8*i)/8]=(uintptr_t)(v+512+i*20);
                if (e) {
                    typedef void (*Pack)(uintptr_t,uintptr_t,unsigned);
                    (*(Pack volatile *)(control+0x7e8))((uintptr_t)v,y,e);
                } else {
                    uintptr_t regs[32];
                    regs[20]=e; regs[21]=(uintptr_t)v; regs[22]=y;
                    ((void (*)(uintptr_t *,unsigned))(guard+UX_ROUTE_DELTA))(regs,7);
                }
                report[25+e]=job[0x390/8]!=(uintptr_t)(v+256) &&
                             job[0x3f8/8]!=(uintptr_t)(v+512) && !job[0x318/8];
                for (unsigned i=0;i<0x558/8;i++) job[i]=backup[i];
            }
            ((void (*)(volatile unsigned *))(guard+STATS_DELTA))(report+20);
            for (unsigned j=0;j<3;j++) {
                unsigned target=j==0 ? 0:j==1 ? 2:1;
                volatile unsigned *row=report+6*j;
                uintptr_t pool=*(const volatile uintptr_t *)0xa033664e0ull;
                row[5]=*(const volatile unsigned *)(pool+16);
                if (((_Bool (*)(unsigned))(guard+SELECT_DELTA))(target))
                    for (unsigned i=0;i<1000 && log[2];i++) sleep_ms(15);
                row[0]=log[1]; row[1]=log[3]; row[2]=log[17]; row[3]=log[7];
                row[4]=diag[41];
                for (unsigned i=0;i<4096;i++)
                    if (*(const volatile unsigned char *)(owner+0x2880+i)) report[18+j/2]=1;
                sleep_ms(500);
            }
            report[27]=diag[33];
            report[28]=0;
            for (unsigned i=0;i<1600*1024/8;i++)
                if (((const volatile uintptr_t *)0xa162d4000ull)[i]) report[28]=1;
            unsigned rc=send_eject_27(control);
            atomic_store(mail+1,rc);
            atomic_store(mail,rc==0x7d5a?27u:99u);
            break;
#elif V60_MODE == 9
            /* Let the host sample the live menu, catalogue, font and IPU
             * before asking the production dispatcher to revoke the card. */
            sleep_ms(25000);
            unsigned rc = send_eject_27(control);
            atomic_store(mail + 1, rc);
            atomic_store(mail, rc == 0x7d5a ? 27u : 99u);
            break;
#elif V60_MODE == 3
            {
                const volatile unsigned *log = (const volatile unsigned *)(guard + AF_LOG);
                uintptr_t owner = *(const volatile uintptr_t *)(control + 0x780);
                const volatile unsigned *diag = (const volatile unsigned *)(owner + 0x3880);
                volatile unsigned *s1 = (volatile unsigned *)(alias + 0x980);
                for (unsigned j = 0; j < 500 && (log[1] != 1 || log[2]); j++) sleep_ms(10);
                s1[0] = log[1]; s1[1] = log[3];
                s1[2] = diag[41];
                s1[3] = log[7];
                atomic_store(mail, 3u);
            }
            break;
#endif
        }
        sleep_ms(25);
    }
    ((void (*)(void))0x40185d98)();
}
