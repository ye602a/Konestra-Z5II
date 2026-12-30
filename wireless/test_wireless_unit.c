/* Clean-room host unit tests for R230 Round 2 (R235 Red-Team Remediation).
 * Covers kshm_proto.h, wd_scan.h, and kboot.c under GCC 13 ASan + UBSan:
 *  - C-1: wd_can_free_shm() strict truth table (never UAF share_mem after Ch0 dispatch)
 *  - H-1 & L-2: 256-round hot-line COH_PING with simulated stale WB cacheline -> COH_EL0_CIVAC latch
 *  - H-2: Exclusive flock single-instance handoff (SIGTERM displacement preserves /tmp/konestra/sendd)
 *  - M-3: Interruptible parse_webdrop_banner() aborts stalled sendd in < 1.5 s (vs 15 s hang)
 *  - Watchdog auto-exit, CRC negative cases, DCF/photo scanner, KBOOT.SH 36 B BSS guard.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../port-z5ii/v050/kshm_proto.h"
#include "../port-z5ii/v050/wd_scan.h"

static int checks = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "UNIT FAIL line %d: %s\n", __LINE__, msg); \
        exit(1); \
    } \
    checks++; \
} while (0)

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void test_sha256_crc32_fx11_and_c1(void) {
    char hex[65];
    kshm_sha256_ctx ctx;
    kshm_sha256_init(&ctx);
    kshm_sha256_final_hex(&ctx, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0, "sha256 empty");
    kshm_sha256_init(&ctx);
    kshm_sha256_update(&ctx, (const uint8_t *)"abc", 3);
    kshm_sha256_final_hex(&ctx, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "sha256 abc");
    CHECK(kshm_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, "crc32 check");

    /* R235 C-1: exhaustive 8-state truth table for share_mem free safety */
    CHECK( wd_can_free_shm(false, false, false), "C-1 pre-ch0 free ok");
    CHECK( wd_can_free_shm(false, false, true),  "C-1 pre-ch0 free ok 2");
    CHECK( wd_can_free_shm(false, true,  false), "C-1 pre-ch0 free ok 3");
    CHECK( wd_can_free_shm(false, true,  true),  "C-1 pre-ch0 free ok 4");
    CHECK(!wd_can_free_shm(true,  false, false), "C-1 post-ch0 booting abort MUST NOT free!");
    CHECK(!wd_can_free_shm(true,  false, true),  "C-1 post-ch0 not up MUST NOT free!");
    CHECK(!wd_can_free_shm(true,  true,  false), "C-1 post-ch0 no exited ack MUST NOT free!");
    CHECK( wd_can_free_shm(true,  true,  true),  "C-1 post-ch0 confirmed exited ack free ok");

    /* R235 M-1: transient card pause (runtime_alive=true, card_ok=false) MUST NOT exit worker */
    CHECK(!wd_should_exit_worker(true,  false), "M-1 transient pause stays alive");
    CHECK(!wd_should_exit_worker(true,  true),  "M-1 normal stays alive");
    CHECK( wd_should_exit_worker(false, false), "M-1 real shutdown exits");
    CHECK( wd_should_exit_worker(false, true),  "M-1 real shutdown exits 2");

    /* R235 M-2: power-off drain barrier */
    CHECK(!wd_drain_complete(1, 0, 0), "M-2 card IO in flight blocks drain");
    CHECK(!wd_drain_complete(0, 1, 0), "M-2 active session blocks drain");
    CHECK(!wd_drain_complete(0, 0, 1), "M-2 worker still running blocks drain");
    CHECK( wd_drain_complete(0, 0, 0), "M-2 clean drain complete");

    /* R230 Round 3/4 (WD_01b + R239-M2): standby/wake decision truth table */
    CHECK(wd_standby_decision(1, 1, true,  0,    true,  false, 0) ==  0, "WD_01b stay paused while cc==1");
    CHECK(wd_standby_decision(1, 1, true,  9999, true,  false, 0) ==  0, "WD_01b stay paused long standby cc==1");
    CHECK(wd_standby_decision(1, 0, true,  0,    true,  false, 0) ==  1, "WD_01b recover on cc 1->0 wake");
    /* R239-M2: slow synchronous event 11 (350..1499ms before NOR sets cc=1) MUST stay paused! */
    CHECK(wd_standby_decision(1, 0, false, 100,  true,  false, 0) ==  0, "R239-M2 wait at 100ms when cc==0");
    CHECK(wd_standby_decision(1, 0, false, 500,  true,  false, 0) ==  0, "R239-M2 slow event 11 500ms stays WAIT");
    CHECK(wd_standby_decision(1, 0, false, 1499, true,  false, 0) ==  0, "R239-M2 slow event 11 1499ms stays WAIT");
    CHECK(wd_standby_decision(1, 0, false, 1500, true,  false, 0) ==  1, "R239-M2 fast bounce recovers at >=1500ms");
    /* R239-M2: back-to-back second standby after continue resets saw_ev11=false & pause_t0=now -> WAIT! */
    {
        bool saw_ev11 = true;
        uint64_t pause_t0 = 1000;
        /* Simulate second event 11 racing re-arm: reset saw_ev11=(cc!=0), pause_t0=now */
        uint32_t cc_now = 0;
        uint64_t now = 2500;
        saw_ev11 = (cc_now != 0u);
        pause_t0 = now;
        CHECK(wd_standby_decision(1, cc_now, saw_ev11, (now + 100) - pause_t0, true, false, 0) == 0,
              "R239-M2 reset after continue prevents instant re-trigger");
    }
    CHECK(wd_standby_decision(1, 1, true,  500,  true,  false, 1) == -1, "WD_01b retire when DataService producer stops");
    CHECK(wd_standby_decision(1, 0, true,  500,  false, false, 0) == -1, "WD_01b retire when card owner lost");
    CHECK(wd_standby_decision(1, 0, true,  500,  true,  true,  0) == -1, "WD_01b retire on abort gate");
    CHECK(wd_standby_decision(2, 0, true,  500,  true,  false, 0) == -1, "WD_01b retire on terminal stop_req==2");

    uint32_t det = wd_pack_fx11_err_detail(0x082001u, WD_SRC_DCIM);
    CHECK((det >> 28) == WD_SRC_DCIM, "fx11 err_detail src");
    CHECK((det & WD_FX11_ERR_DETAIL_FLAG) != 0u, "fx11 err_detail marker set");
    CHECK((det & 0x07FFFFFFu) == 0x082001u, "fx11 err_detail payload");
    /* R239-L3: zero payload (e.g. DMA_SHORT got=0 / ACK_TMO slot=0) still preserves bit-27 marker */
    uint32_t det0 = wd_pack_fx11_err_detail(0u, WD_SRC_DCIM);
    CHECK((det0 & WD_FX11_ERR_DETAIL_FLAG) != 0u && (det0 & 0x07FFFFFFu) == 0u, "R239-L3 zero detail keeps marker");
    CHECK((wd_pack_fx11_pin(99999999u, WD_SRC_DCIM) & WD_FX11_ERR_DETAIL_FLAG) == 0u,
          "8-digit max PIN strictly disjoint from err_detail flag");

    uint32_t hdr = wd_pack_fx11_hdr(WD_STATE_SERVING, KSHM_COH_EL0_CIVAC, -13, 2, 1, 1, 0, 1);
    CHECK(((hdr >> 24) & 0xFFu) == WD_FX11_TAG, "fx11 tag");
    CHECK(((hdr >> 20) & 0xFu) == WD_STATE_SERVING, "fx11 state");
    CHECK(((hdr >> 16) & 0xFu) == KSHM_COH_EL0_CIVAC, "fx11 coh_mode");
    CHECK((int8_t)((hdr >> 8) & 0xFFu) == -13, "fx11 err");
    CHECK(((hdr >> 4) & 0xFu) == 2u, "fx11 sessions_ok");
    CHECK((hdr & 0xFu) == 0x7u, "fx11 flags");

    uint32_t coh = wd_pack_fx11_coh(256u, 0u);
    CHECK((coh >> 16) == 256u && (coh & 0xFFFFu) == 0u, "fx11 coh pack");
    uint32_t pin = wd_pack_fx11_pin(12345678u, WD_SRC_DCIM);
    CHECK((pin >> 28) == WD_SRC_DCIM && (pin & 0x0FFFFFFFu) == 12345678u, "fx11 pin pack");
    CHECK(wd_parse_pin_u32("00421999") == 421999u, "parse pin leading zero");
    CHECK(wd_parse_pin_u32("123") == 0u && wd_parse_pin_u32("1234a678") == 0u, "parse bad pin");
}

static void test_wd_scan_and_kboot_patch(void) {
    uint32_t num = 0;
    CHECK(wd_parse_dcf_dir("100NCZ52", &num) && num == 100u, "dcf 100NCZ52");
    CHECK(wd_parse_dcf_dir("999NIKON", &num) && num == 999u, "dcf 999NIKON");
    CHECK(!wd_parse_dcf_dir("099NCZ52", &num), "dcf <100 rejected");
    CHECK(!wd_parse_dcf_dir("100NCZ5", &num), "dcf short rejected");
    CHECK(!wd_parse_dcf_dir("100NCZ520", &num), "dcf long rejected");
    CHECK(!wd_parse_dcf_dir("100NCZ!2", &num), "dcf bad char rejected");

    CHECK(wd_is_photo_name("DSC_0001.JPG"), "jpg ok");
    CHECK(wd_is_photo_name("dsc_9999.hif"), "hif lower ok");
    CHECK(!wd_is_photo_name("._DSC_9999.JPG"), "macos dot-underscore rejected");
    CHECK(!wd_is_photo_name("_DSC0001.JPG"), "leading underscore rejected");
    CHECK(!wd_is_photo_name("DSC_0001.NEF"), "nef excluded");
    CHECK(!wd_is_photo_name(".JPG"), "short hidden rejected");
    CHECK(wd_strcasecmp_ascii("DSC_0010.JPG", "DSC_0009.JPG") > 0, "lex order");

    char ipbuf[32];
    wd_fmt_ip_port(ipbuf, sizeof(ipbuf), 0xC0A80101u, 53317u);
    CHECK(strcmp(ipbuf, "192.168.1.1:53317") == 0, "fmt ip:port");

    char good[256];
    strcpy(good, "sh eval \"mv -f /tmp/konestra/kboot.$$ /tmp/konestra/kboot && /tmp/konestra/kboot 0x00000000\" </dev/null >/dev/null 2>&1 &\r\n");
    size_t n = wd_patch_kboot_sh(good, strlen(good), 0x0034A000u);
    CHECK(n > 0 && strstr(good, "0x0034a000") != NULL && good[n - 1] == '&', "patch kboot atomic mv ok");

    char bad_tok[128];
    strcpy(bad_tok, "sh /tmp/very_long_first_token_overflow_test 0x00000000 &");
    CHECK(wd_patch_kboot_sh(bad_tok, strlen(bad_tok), 0x0034A000u) == 0, "reject non-eval first token");

    char bad_amp[128];
    strcpy(bad_amp, "sh eval \"/tmp/konestra/kboot 0x00000000\"");
    CHECK(wd_patch_kboot_sh(bad_amp, strlen(bad_amp), 0x0034A000u) == 0, "reject missing &");

    char bad_align[128];
    strcpy(bad_align, "sh eval \"/tmp/konestra/kboot 0x00000000\" &");
    CHECK(wd_patch_kboot_sh(bad_align, strlen(bad_align), 0x0034A123u) == 0, "reject unaligned off");
}

static void test_ctrl_validation(void) {
    kshm_rtos_ctrl_t c;
    memset(&c, 0, sizeof(c));
    CHECK(kshm_validate_ctrl(NULL, 0, 0) == KSHM_ERR_BAD_HDR, "null ctrl");
    c.magic = KSHM_CTRL_MAGIC;
    c.version = KSHM_VERSION;
    c.cmd = KSHM_CMD_COH_PING;
    c.seq = 1;
    c.data_off = 0;
    c.data_len = 32;
    CHECK(kshm_validate_ctrl(&c, 0, 0) == KSHM_ERR_BAD_RANGE, "coh len != 64");
    c.data_len = 64;
    c.data_off = KSHM_RING_SIZE - 32;
    CHECK(kshm_validate_ctrl(&c, 0, 0) == KSHM_ERR_BAD_RANGE, "coh oob");
    c.data_off = 0;
    CHECK(kshm_validate_ctrl(&c, 0, 0) == KSHM_OK, "coh valid");
    c.cmd = KSHM_CMD_WIFI_QUERY;
    CHECK(kshm_validate_ctrl(&c, 0, 0) == KSHM_OK, "wifi query valid");
    c.cmd = 99;
    CHECK(kshm_validate_ctrl(&c, 0, 0) == KSHM_ERR_BAD_HDR, "bad cmd");
}

static uint32_t wait_ack(volatile kshm_linux_stat_t *st, uint32_t seq) {
    for (int i = 0; i < 4000; i++) {
        __sync_synchronize();
        if (st->ack_seq == seq) return st->state;
        usleep(1000);
    }
    fprintf(stderr, "UNIT FAIL: timeout waiting ack_seq=%u (got %u state=%u)\n",
            seq, st->ack_seq, st->state);
    exit(2);
}

static void issue(volatile kshm_rtos_ctrl_t *ctrl, uint32_t cmd, uint32_t *seq,
                  uint32_t sess, uint32_t mode, uint32_t off, uint32_t len,
                  uint64_t fsize, uint32_t crc, uint32_t flags) {
    (*seq)++;
    ctrl->magic = KSHM_CTRL_MAGIC;
    ctrl->version = KSHM_VERSION;
    ctrl->cmd = cmd;
    ctrl->session_id = sess;
    ctrl->mode = mode;
    ctrl->data_off = off;
    ctrl->data_len = len;
    ctrl->file_size = fsize;
    ctrl->chunk_crc32 = crc;
    ctrl->flags = flags;
    ctrl->rtos_hb++;
    __sync_synchronize();
    ctrl->seq = *seq;
    __sync_synchronize();
}

static void run_256_coh(volatile kshm_rtos_ctrl_t *ctrl, volatile kshm_linux_stat_t *st,
                        kshm_out_t *out, uint8_t *ring, uint32_t *seq, uint32_t extra_flags) {
    for (uint32_t r = 0; r < KSHM_COH_REQUIRED_ROUNDS; r++) {
        uint8_t pat[64], exp[64];
        kshm_coh_fill(pat, 0x20261229u, r);
        kshm_coh_transform(pat, exp, r);
        uint32_t off = (r < 128u) ? 0u : ((r & 3u) * 64u);
        memcpy(ring + off, pat, 64);
        issue(ctrl, KSHM_CMD_COH_PING, seq, 0, 0, off, 64, 0, kshm_crc32(pat, 64), r | extra_flags);
        CHECK(wait_ack(st, *seq) == KSHM_STATE_IDLE, "coh round ack");
        CHECK(memcmp(out->coh_echo, exp, 64) == 0, "coh echo match");
        CHECK(out->coh_echo_crc == kshm_crc32(exp, 64), "coh echo crc match");
        CHECK(out->coh_rounds == r + 1u, "coh rounds monotonic");
    }
}

static void stage_script(volatile kshm_rtos_ctrl_t *ctrl, volatile kshm_linux_stat_t *st,
                         kshm_meta_t *meta, uint8_t *ring, uint32_t *seq, const char *script, uint32_t mflags) {
    size_t slen = strlen(script);
    char ssha[65];
    kshm_sha256_ctx sctx;
    kshm_sha256_init(&sctx);
    kshm_sha256_update(&sctx, (const uint8_t *)script, slen);
    kshm_sha256_final_hex(&sctx, ssha);

    memset(meta, 0, sizeof(*meta));
    strcpy(meta->stage_name, "sendd");
    strcpy(meta->stage_sha256, ssha);
    meta->stage_total_size = slen;
    meta->flags = mflags;
    issue(ctrl, KSHM_CMD_STAGE_BEGIN, seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, *seq) == KSHM_STATE_STAGING, "stage begin");
    memcpy(ring, script, slen);
    issue(ctrl, KSHM_CMD_STAGE_CHUNK, seq, 0, 0, 0, (uint32_t)slen, 0, kshm_crc32(ring, slen), 0);
    CHECK(wait_ack(st, *seq) == KSHM_STATE_STAGING, "stage chunk");
    issue(ctrl, KSHM_CMD_STAGE_FINISH, seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, *seq) == KSHM_STATE_IDLE, "stage finish");
}

static bool wait_ready(volatile kshm_linux_stat_t *st) {
    for (int i = 0; i < 3000; i++) {
        __sync_synchronize();
        if (st->magic == KSHM_STAT_MAGIC && st->state == KSHM_STATE_IDLE) return true;
        usleep(1000);
    }
    return false;
}

static void test_kboot_full_and_r235_regressions(const char *kboot_bin) {
    char shm_path[] = "/tmp/r230_unit_shm_XXXXXX";
    int fd = mkstemp(shm_path);
    CHECK(fd >= 0, "mkstemp");
    CHECK(ftruncate(fd, KSHM_TOTAL_SIZE) == 0, "ftruncate");
    uint8_t *shm = mmap(NULL, KSHM_TOTAL_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(shm != MAP_FAILED, "mmap");

    volatile kshm_rtos_ctrl_t  *ctrl = (volatile kshm_rtos_ctrl_t *)(shm + KSHM_CTRL_OFF);
    volatile kshm_linux_stat_t *st   = (volatile kshm_linux_stat_t *)(shm + KSHM_STAT_OFF);
    kshm_meta_t                *meta = (kshm_meta_t *)(shm + KSHM_META_OFF);
    kshm_out_t                 *out  = (kshm_out_t *)(shm + KSHM_OUT_OFF);
    uint8_t                    *ring = shm + KSHM_RING_OFF;

    /* === Test A: Standard WB direct + 2 WebDrop sessions + M-3 fast banner abort === */
    memset(shm, 0, KSHM_TOTAL_SIZE);
    pid_t kb = fork();
    CHECK(kb >= 0, "fork kboot A");
    if (kb == 0) {
        execl(kboot_bin, kboot_bin, "0", "--foreground", "--shm-file", shm_path, (char *)NULL);
        _exit(127);
    }
    CHECK(wait_ready(st), "kboot A ready");

    uint32_t seq = 0;
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->stage_name, "sendd");
    issue(ctrl, KSHM_CMD_STAGE_BEGIN, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_COH_REQUIRED, "coh gate enforced");

    run_256_coh(ctrl, st, out, ring, &seq, 0u);
    CHECK(out->coh_mode == KSHM_COH_WB_DIRECT && out->coh_err == 0, "coh wb direct 0 err");

    const char *mock_ok =
        "#!/bin/sh\n"
        "if [ \"$1\" = \"web\" ]; then\n"
        "  echo 'PIN 87654321'\n"
        "  i=0; while [ $i -lt 33 ]; do\n"
        "    printf '                                                                  \\n'\n"
        "    i=$((i+1))\n"
        "  done\n"
        "  echo 'URL http://127.0.0.1:53317'\n"
        "fi\n"
        "cat > /dev/null\n"
        "exit 0\n";
    stage_script(ctrl, st, meta, ring, &seq, mock_ok, 0u);

    for (uint32_t sess = 1; sess <= 2; sess++) {
        memset(meta, 0, sizeof(*meta));
        strcpy(meta->filename, sess == 1 ? "SENDTEST.JPG" : "DSC_0002.JPG");
        meta->port = 53317;
        meta->flags = KSHM_META_FLAG_ALLOW_LOOPBACK;
        issue(ctrl, KSHM_CMD_SESS_START, &seq, sess, KSHM_MODE_WEBDROP, 0, 0, 65536ULL, 0, 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "webdrop start");
        memset(ring, (int)(0x30 + sess), 65536);
        issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, sess, KSHM_MODE_WEBDROP, 0, 65536, 65536ULL,
              kshm_crc32(ring, 65536), 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "webdrop chunk");
        issue(ctrl, KSHM_CMD_DATA_EOF, &seq, sess, KSHM_MODE_WEBDROP, 0, 0, 65536ULL, 0, 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_IDLE, "webdrop eof");
        CHECK(out->sessions_ok == sess, "sessions_ok incremented");
    }

    /* R235 M-3: Stalled sendd in parse_webdrop_banner() MUST abort in < 1.5 s (not 15 s!) */
    const char *mock_stalled = "#!/bin/sh\nsleep 30\n";
    stage_script(ctrl, st, meta, ring, &seq, mock_stalled, 0u);
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->filename, "STALL.JPG");
    meta->port = 53317;
    meta->flags = KSHM_META_FLAG_ALLOW_LOOPBACK;
    issue(ctrl, KSHM_CMD_SESS_START, &seq, 3, KSHM_MODE_WEBDROP, 0, 0, 65536ULL, 0, 0);
    usleep(120000); /* Let sendd enter sleep 30 inside parse_webdrop_banner */
    uint64_t t_abort = now_ms();
    issue(ctrl, KSHM_CMD_SESS_ABORT, &seq, 3, KSHM_MODE_WEBDROP, 0, 0, 65536ULL, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ABORTED, "M-3 stalled banner aborted");
    uint64_t dt_abort = now_ms() - t_abort;
    CHECK(dt_abort < 1500ULL, "M-3 banner abort took < 1.5s");

    /* R230 Round 3: 8,498,925 B (130 chunks, > 8 MiB) streaming + premature sendd exit status */
    {
        stage_script(ctrl, st, meta, ring, &seq, mock_ok, 0u);
        uint64_t big_sz = 8498925ULL;
        memset(meta, 0, sizeof(*meta));
        strcpy(meta->filename, "DSC_4024.JPG");
        meta->port = 53317;
        meta->flags = KSHM_META_FLAG_ALLOW_LOOPBACK;
        issue(ctrl, KSHM_CMD_SESS_START, &seq, 4, KSHM_MODE_WEBDROP, 0, 0, big_sz, 0, 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "8.5MB start");
        uint64_t sent = 0;
        unsigned idx = 0;
        while (sent < big_sz) {
            uint32_t want = (big_sz - sent > KSHM_MAX_CHUNK) ? KSHM_MAX_CHUNK : (uint32_t)(big_sz - sent);
            uint32_t off = (idx % 3u) * KSHM_MAX_CHUNK;
            memset(ring + off, (int)((idx * 17u) & 0xFFu), want);
            issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, 4, KSHM_MODE_WEBDROP, off, want, big_sz,
                  kshm_crc32(ring + off, want), 0);
            CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "8.5MB chunk ack");
            sent += want;
            idx++;
        }
        CHECK(idx == 130u && sent == big_sz, "8.5MB exact 130 chunks");
        issue(ctrl, KSHM_CMD_DATA_EOF, &seq, 4, KSHM_MODE_WEBDROP, 0, 0, big_sz, 0, 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_IDLE, "8.5MB eof");
        CHECK(out->sessions_ok == 3u, "8.5MB sessions_ok == 3");

        /* Premature sendd exit (exit 42 after 1 chunk) must report last_pipe_errno & last_sendd_status */
        const char *mock_die =
            "#!/bin/sh\n"
            "echo 'PIN 11223344'\n"
            "i=0; while [ $i -lt 33 ]; do\n"
            "  printf '                                                                  \\n'\n"
            "  i=$((i+1))\n"
            "done\n"
            "echo 'URL http://127.0.0.1:53317'\n"
            "exit 42\n";
        stage_script(ctrl, st, meta, ring, &seq, mock_die, 0u);
        memset(meta, 0, sizeof(*meta));
        strcpy(meta->filename, "DIE.JPG");
        meta->port = 53317;
        meta->flags = KSHM_META_FLAG_ALLOW_LOOPBACK;
        issue(ctrl, KSHM_CMD_SESS_START, &seq, 5, KSHM_MODE_WEBDROP, 0, 0, 131072ULL, 0, 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "die start");
        usleep(50000); /* Let mock_die exit 42 and close stdin */
        memset(ring, 0x55, 65536);
        issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, 5, KSHM_MODE_WEBDROP, 0, 65536, 131072ULL,
              kshm_crc32(ring, 65536), 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_IO, "die chunk KSHM_ERR_IO");
        CHECK(out->last_pipe_errno == EPIPE && out->last_sendd_status == 42u, "die captured EPIPE + exit 42");
    }

    issue(ctrl, KSHM_CMD_DAEMON_EXIT, &seq, 5, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_EXITED, "daemon exit A");
    int wst = 0;
    CHECK(waitpid(kb, &wst, 0) == kb && WIFEXITED(wst) && WEXITSTATUS(wst) == 0, "kboot A exit 0");

    /* === Test B (R235 H-1 + L-2): Simulated stale WB cacheline triggers COH_EL0_CIVAC latch === */
    memset(shm, 0, KSHM_TOTAL_SIZE);
    pid_t kb_stale = fork();
    CHECK(kb_stale >= 0, "fork kboot H-1");
    if (kb_stale == 0) {
        execl(kboot_bin, kboot_bin, "0", "--foreground", "--shm-file", shm_path,
              "--sim-stale-coh", (char *)NULL);
        _exit(127);
    }
    CHECK(wait_ready(st), "kboot H-1 ready");
    seq = 0;
    run_256_coh(ctrl, st, out, ring, &seq, 0u);
    CHECK(out->coh_mode == KSHM_COH_EL0_CIVAC && out->coh_rounds == 256u && out->coh_err == 0u,
          "H-1 stale cacheline recovered & latched COH_EL0_CIVAC");
    /* Also verify L-2 KSHM_META_FLAG_FORCE_CIVAC accepted cleanly */
    stage_script(ctrl, st, meta, ring, &seq, mock_ok, KSHM_META_FLAG_FORCE_CIVAC);
    issue(ctrl, KSHM_CMD_DAEMON_EXIT, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_EXITED, "daemon exit H-1");
    CHECK(waitpid(kb_stale, &wst, 0) == kb_stale && WIFEXITED(wst) && WEXITSTATUS(wst) == 0, "kboot H-1 exit 0");

    /* === Test C (R235 H-2): Exclusive flock handoff preserves /tmp/konestra/sendd === */
    char shm_path2[] = "/tmp/r230_unit_shm2_XXXXXX";
    int fd2 = mkstemp(shm_path2);
    CHECK(fd2 >= 0 && ftruncate(fd2, KSHM_TOTAL_SIZE) == 0, "shm2");
    uint8_t *shm2 = mmap(NULL, KSHM_TOTAL_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 0);
    CHECK(shm2 != MAP_FAILED, "mmap shm2");
    memset(shm, 0, KSHM_TOTAL_SIZE);
    memset(shm2, 0, KSHM_TOTAL_SIZE);

    pid_t kb1 = fork();
    CHECK(kb1 >= 0, "fork kboot H-2 #1");
    if (kb1 == 0) {
        execl(kboot_bin, kboot_bin, "0", "--foreground", "--shm-file", shm_path, (char *)NULL);
        _exit(127);
    }
    CHECK(wait_ready(st), "H-2 #1 ready");
    seq = 0;
    run_256_coh(ctrl, st, out, ring, &seq, 0u);
    stage_script(ctrl, st, meta, ring, &seq, mock_ok, 0u);
    struct stat sb;
    CHECK(stat("/tmp/konestra/sendd", &sb) == 0, "H-2 sendd staged before #2");

    /* Spawn #2 via atomic mv -f (R235 H-2 ETXTBSY test!) while #1 is STILL RUNNING ->
     * proves replacing an executing ELF via mv -f NEVER hits ETXTBSY, #2 displaces #1 via
     * flock+SIGTERM, and /tmp/konestra/sendd survives!
     */
    char cmd_h2[512];
    snprintf(cmd_h2, sizeof(cmd_h2),
             "cp %s /tmp/konestra/kboot.tmp && chmod 700 /tmp/konestra/kboot.tmp && "
             "mv -f /tmp/konestra/kboot.tmp /tmp/konestra/kboot",
             kboot_bin);
    CHECK(system(cmd_h2) == 0, "H-2 atomic mv -f over running binary (no ETXTBSY)");
    pid_t kb2 = fork();
    CHECK(kb2 >= 0, "fork kboot H-2 #2");
    if (kb2 == 0) {
        execl("/tmp/konestra/kboot", "/tmp/konestra/kboot", "0", "--foreground", "--shm-file", shm_path2, (char *)NULL);
        _exit(127);
    }
    volatile kshm_rtos_ctrl_t  *ctrl2 = (volatile kshm_rtos_ctrl_t *)(shm2 + KSHM_CTRL_OFF);
    volatile kshm_linux_stat_t *st2   = (volatile kshm_linux_stat_t *)(shm2 + KSHM_STAT_OFF);
    CHECK(waitpid(kb1, &wst, 0) == kb1 && WIFEXITED(wst) && WEXITSTATUS(wst) == 0, "H-2 #1 displaced cleanly");
    CHECK(wait_ready(st2), "H-2 #2 took over lock and reached IDLE");
    CHECK(stat("/tmp/konestra/sendd", &sb) == 0, "H-2 #1 displacement did NOT delete /tmp/konestra/sendd!");
    uint32_t seq2 = 0;
    issue(ctrl2, KSHM_CMD_DAEMON_EXIT, &seq2, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st2, seq2) == KSHM_STATE_EXITED, "H-2 #2 clean exit");
    CHECK(waitpid(kb2, &wst, 0) == kb2 && WIFEXITED(wst) && WEXITSTATUS(wst) == 0, "H-2 #2 exit 0");
    CHECK(stat("/tmp/konestra/sendd", &sb) != 0, "H-2 #2 cleaned up sendd on normal exit");
    munmap(shm2, KSHM_TOTAL_SIZE);
    close(fd2);
    unlink(shm_path2);

    /* === Test D: Watchdog auto-exit (250 ms timeout) === */
    memset(shm, 0, KSHM_TOTAL_SIZE);
    pid_t kb_wd = fork();
    CHECK(kb_wd >= 0, "fork kboot watchdog");
    if (kb_wd == 0) {
        execl(kboot_bin, kboot_bin, "0", "--foreground", "--shm-file", shm_path,
              "--watchdog-ms", "250", (char *)NULL);
        _exit(127);
    }
    CHECK(waitpid(kb_wd, &wst, 0) == kb_wd && WIFEXITED(wst) && WEXITSTATUS(wst) == 0, "watchdog exit 0");
    CHECK(st->state == KSHM_STATE_EXITED && st->err_code == KSHM_ERR_WATCHDOG, "watchdog status");

    munmap(shm, KSHM_TOTAL_SIZE);
    close(fd);
    unlink(shm_path);
}

int main(int argc, char **argv) {
    test_sha256_crc32_fx11_and_c1();
    test_wd_scan_and_kboot_patch();
    test_ctrl_validation();
    if (argc >= 2) test_kboot_full_and_r235_regressions(argv[1]);
    printf("R230_R2_HOST_UNIT_PASS checks=%d\n", checks);
    return 0;
}
