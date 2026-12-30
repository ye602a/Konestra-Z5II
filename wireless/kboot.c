/* Clean-room Z5II CPU3 Bootstrapper & /dev/oscom_memhelper 256 KiB SHM Bridge.
 * Upgraded for Route 1 Phase 1 (Smart Dual-Mode Auto-STA + Auto-5GHz AP + Captive Portal):
 *  - Preserves 100% of R230 Round 4 (R235/R239/R240 GO):
 *      * Stage 1 mandatory 256-round 64 B hardware cache coherence gate + EL0 dc cvac/civac
 *      * Exclusive flock on /tmp/konestra/kboot.lock with SIGTERM handoff
 *      * Interruptible 50 ms poll slices + 30 s watchdog + sendd waitpid/errno capture
 *  - Adds Route 1 Phase 1 strictly inside /tmp/konestra/ (ZERO /etc writes!):
 *      * KSHM_CMD_WIFI_STA_JOIN: /tmp/konestra/wpa.conf (up to 4 prioritized SSIDs),
 *        2.5 s fast-miss timeout, udhcpc -> net.env (IP + default gateway IP)
 *      * KSHM_CMD_WIFI_AP_START: ephemeral random WPA2 passphrase + URL token,
 *        5 GHz hw_mode=a VHT80 preferred with 500 ms NO-IR/failure auto-fallback to
 *        2.4 GHz hw_mode=g ch 6, udhcpd 192.168.42.1/24 (option 0x72 unrestricted in
 *        2-stage QR mode; router+dns in optional Captive Portal mode)
 *      * KSHM_CMD_DISCOVER: LocalSend v2 multicast + simultaneous gateway unicast probe
 *        populating up to 8 peers in kshm_out_t
 *      * KSHM_CMD_POLL_STATUS: monitors /tmp/konestra/udhcpd.leases (+ /proc/net/arp)
 *        to trigger Stage-1 -> Stage-2 QR auto-flip the instant a client IP is leased
 *      * KSHM_CMD_NET_DOWN: strict ordered teardown barrier BEFORE RTOS wm_radio_off
 *        (kills & reaps sendd/hostapd/udhcpd/wpa_supplicant/udhcpc, flushes & downs wlan0,
 *        cleans /tmp/konestra net state, ACKs KSHM_STATE_NET_DOWN).
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <linux/wireless.h>
#include <netinet/in.h>
#include <poll.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../port-z5ii/v050/kshm_proto.h"

#define KONESTRA_DIR         "/tmp/konestra"
#define SENDD_BIN            "/tmp/konestra/sendd"
#define KBOOT_BIN            "/tmp/konestra/kboot"
#define DEFAULT_LOCK_PATH    "/tmp/konestra/kboot.lock"
#define WPA_CONF_PATH        "/tmp/konestra/wpa.conf"
#define WPA_CTRL_DIR         "/tmp/konestra/wpa_ctrl"
#define HOSTAPD_CONF_PATH    "/tmp/konestra/hostapd.conf"
#define HOSTAPD_CTRL_DIR     "/tmp/konestra/hostapd_ctrl"
#define UDHCPD_CONF_PATH     "/tmp/konestra/udhcpd.conf"
#define UDHCPD_LEASES_PATH   "/tmp/konestra/udhcpd.leases"
#define UDHCPC_SCRIPT_PATH   "/tmp/konestra/udhcpc.sh"
#define NET_ENV_PATH         "/tmp/konestra/net.env"
#define DEFAULT_WATCHDOG_MS  10000ULL

/* RFC 8910 Option 114 = "urn:ietf:params:capport:unrestricted" in hex */
#define CAPPORT_UNRESTRICTED_HEX \
    "75726e3a696574663a706172616d733a636170706f72743a756e72657374726963746564"

static bool g_el0_cache_ok = false;
static volatile sig_atomic_t g_sigterm = 0;
static const char *g_net_bin_dir = NULL;
static const char *g_sendd_override = NULL;

static void sigterm_handler(int sig) {
    (void)sig;
    g_sigterm = 1;
}

#ifdef __aarch64__
static sigjmp_buf g_cache_jmp;
static void cache_sig_handler(int sig) {
    (void)sig;
    siglongjmp(g_cache_jmp, 1);
}

static bool probe_el0_cache_ops(void) {
    _Alignas(64) volatile uint8_t scratch[64];
    memset((void *)scratch, 0x5Au, sizeof(scratch));
    struct sigaction sa, old_ill, old_segv;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = cache_sig_handler;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGILL, &sa, &old_ill) != 0) return false;
    if (sigaction(SIGSEGV, &sa, &old_segv) != 0) {
        sigaction(SIGILL, &old_ill, NULL);
        return false;
    }
    bool ok = false;
    if (sigsetjmp(g_cache_jmp, 1) == 0) {
        uintptr_t p = (uintptr_t)scratch;
        __asm__ volatile(
            "dc cvac, %0\n\t"
            "dsb sy\n\t"
            "dc civac, %0\n\t"
            "dsb sy\n\t"
            :: "r"(p) : "memory");
        ok = true;
    }
    sigaction(SIGILL, &old_ill, NULL);
    sigaction(SIGSEGV, &old_segv, NULL);
    return ok;
}

static void el0_dc_cvac(const void *addr, size_t len) {
    if (!g_el0_cache_ok || !addr || len == 0) return;
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void el0_dc_civac(const void *addr, size_t len) {
    if (!g_el0_cache_ok || !addr || len == 0) return;
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
#else
static bool probe_el0_cache_ops(void) { return false; }
static void el0_dc_cvac(const void *addr, size_t len) { (void)addr; (void)len; }
static void el0_dc_civac(const void *addr, size_t len) { (void)addr; (void)len; }
#endif

static uint64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int parse_proc_kb(pid_t pid, const char *key) {
    char path[64], buf[4096];
    snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    const char *p = strstr(buf, key);
    if (!p) return -1;
    return atoi(p + strlen(key));
}

static int parse_proc_write_bytes(pid_t pid) {
    char path[64], buf[2048];
    snprintf(path, sizeof(path), "/proc/%d/io", (int)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    const char *p = strstr(buf, "\nwrite_bytes:");
    if (!p) return -1;
    return atoi(p + 13);
}

static uint32_t count_leaked_tmp_files(void) {
    DIR *d = opendir(KONESTRA_DIR);
    if (!d) return 0;
    uint32_t extra = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") ||
            !strcmp(de->d_name, "sendd") || !strcmp(de->d_name, "kboot") ||
            !strcmp(de->d_name, "kboot.lock"))
            continue;
        extra++;
    }
    closedir(d);
    return extra;
}

static void detach_daemon(void) {
    pid_t p1 = fork();
    if (p1 < 0) _exit(10);
    if (p1 > 0) _exit(0);
    if (setsid() < 0) _exit(11);
    pid_t p2 = fork();
    if (p2 < 0) _exit(12);
    if (p2 > 0) _exit(0);
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, 0);
        dup2(devnull, 1);
        dup2(devnull, 2);
        if (devnull > 2) close(devnull);
    }
    if (chdir("/") != 0) { /* non-fatal */ }
}

static int acquire_instance_lock(const char *lock_path) {
    (void)mkdir(KONESTRA_DIR, 0700);
    int lfd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lfd < 0) return -1;
    if (flock(lfd, LOCK_EX | LOCK_NB) != 0) {
        char pidbuf[32];
        memset(pidbuf, 0, sizeof(pidbuf));
        ssize_t n = pread(lfd, pidbuf, sizeof(pidbuf) - 1, 0);
        pid_t old_pid = (n > 0) ? (pid_t)atoi(pidbuf) : -1;
        if (old_pid > 1 && old_pid != getpid()) {
            (void)kill(old_pid, SIGTERM);
        }
        bool got = false;
        uint64_t end = mono_ms() + 1500ULL;
        while (mono_ms() < end) {
            if (flock(lfd, LOCK_EX | LOCK_NB) == 0) { got = true; break; }
            usleep(10000);
        }
        if (!got && old_pid > 1 && old_pid != getpid()) {
            (void)kill(old_pid, SIGKILL);
            uint64_t end2 = mono_ms() + 500ULL;
            while (mono_ms() < end2) {
                if (flock(lfd, LOCK_EX | LOCK_NB) == 0) { got = true; break; }
                usleep(10000);
            }
        }
        if (!got) {
            close(lfd);
            return -1;
        }
    }
    if (ftruncate(lfd, 0) == 0) {
        char self[32];
        int len = snprintf(self, sizeof(self), "%d\n", (int)getpid());
        if (len > 0) {
            ssize_t w = pwrite(lfd, self, (size_t)len, 0);
            (void)w;
        }
    }
    return lfd;
}

static bool safe_stage_name(const char *s) {
    if (!s || !*s || strlen(s) > 48) return false;
    for (const char *p = s; *p; p++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    if (strstr(s, "..")) return false;
    return true;
}

static bool safe_wifi_str(const char *s, size_t max_len) {
    if (!s || !*s) return false;
    size_t len = strlen(s);
    if (len == 0 || len > max_len) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c > 0x7Eu || c == '"' || c == '\\' || c == ';' || c == '`') return false;
    }
    return true;
}

/* R246 M-1: Strictly restrict AP SSID prefix to [A-Za-z0-9_-] (no ':' or ',' QR injection!) */
static bool safe_ap_prefix(const char *s, size_t max_len) {
    if (!s || !*s) return false;
    size_t len = strlen(s);
    if (len == 0 || len > max_len) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

static bool send_replay_pipe_fd(int sock_fd, int pipe_rd_fd) {
    char ok = 'K';
    struct iovec iov = { .iov_base = &ok, .iov_len = 1 };
    union {
        char buf[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } u;
    memset(&u, 0, sizeof(u));
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = u.buf;
    msg.msg_controllen = sizeof(u.buf);
    struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
    cm->cmsg_level = SOL_SOCKET;
    cm->cmsg_type = SCM_RIGHTS;
    cm->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cm), &pipe_rd_fd, sizeof(int));
    return sendmsg(sock_fd, &msg, MSG_NOSIGNAL) == 1;
}

static void sample_mem(pid_t sendd_pid, kshm_linux_stat_t *st, kshm_out_t *out) {
    int sr = parse_proc_kb(getpid(), "VmRSS:");
    int sh = parse_proc_kb(getpid(), "VmHWM:");
    if (sr > 0) out->self_vm_rss_kb = (uint32_t)sr;
    if (sh > 0 && (uint32_t)sh > out->self_vm_hwm_kb) out->self_vm_hwm_kb = (uint32_t)sh;
    if (sendd_pid > 0) {
        int r = parse_proc_kb(sendd_pid, "VmRSS:");
        int h = parse_proc_kb(sendd_pid, "VmHWM:");
        int wb = parse_proc_write_bytes(sendd_pid);
        if (r > 0 && (uint32_t)r > st->vm_rss_kb) st->vm_rss_kb = (uint32_t)r;
        if (h > 0 && (uint32_t)h > st->vm_hwm_kb) st->vm_hwm_kb = (uint32_t)h;
        if (wb >= 0) out->sendd_write_bytes = (uint32_t)wb;
        if (r > 0 || h > 0) out->sendd_samples++;
    }
}

static int wlan0_exists_tri(void) {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    memcpy(ifr.ifr_name, "wlan0", 5);
    int rc = ioctl(s, SIOCGIFFLAGS, &ifr);
    int err = errno;
    close(s);
    if (rc == 0) return 1;
    if (err == ENODEV) return 0;
    return -1;
}

static bool wlan0_exists(void) {
    return wlan0_exists_tri() == 1;
}

/* R267 [H-1]: Strict tri-state probe: -1=probe error, 0=genuinely DOWN/absent, 1=UP. */
static int wlan0_is_up_tri(void) {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    memcpy(ifr.ifr_name, "wlan0", 5);
    int rc = ioctl(s, SIOCGIFFLAGS, &ifr);
    int err = errno;
    close(s);
    if (rc < 0) return (err == ENODEV) ? 0 : -1;
    return (ifr.ifr_flags & IFF_UP) ? 1 : 0;
}

/* Read-only query of wlan0 interface (NEVER modifies interface state). */
/* BORROW diagnostics: ESSID only. Do not read daemon configuration,
 * credentials, change the link or issue SET operations. Unsupported WEXT
 * is common on nl80211-only radios. Keep the result empty in that case. */
static void borrowed_ssid(char *dst,size_t cap) {
    memset(dst,0,cap);
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
    if (fd<0) return;
    char buf[IW_ESSID_MAX_SIZE+1]={0};
    struct iwreq req={0};
    memcpy(req.ifr_name,"wlan0",6);
    req.u.essid.pointer=buf;
    req.u.essid.length=sizeof buf;
    if (!ioctl(fd,SIOCGIWESSID,&req)) {
        size_t len=req.u.essid.length;
        if (len && len<=sizeof buf && !buf[len-1]) len--;
        if (len && len<=IW_ESSID_MAX_SIZE && len<cap && !memchr(buf,0,len))
            memcpy(dst,buf,len);
    }
    close(fd);
}
static void query_wlan0(uint32_t *out_wifi_state, uint32_t *out_ip_be32, char ip_str[32]) {
    *out_wifi_state = KSHM_WIFI_NO_WLAN0;
    *out_ip_be32 = 0u;
    ip_str[0] = '\0';

    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return;

    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    memcpy(ifr.ifr_name, "wlan0", 5);
    if (ioctl(s, SIOCGIFFLAGS, &ifr) != 0 || (ifr.ifr_flags & IFF_UP) == 0) {
        close(s);
        return;
    }
    memset(&ifr, 0, sizeof(ifr));
    memcpy(ifr.ifr_name, "wlan0", 5);
    if (ioctl(s, SIOCGIFADDR, &ifr) != 0) {
        close(s);
        return;
    }
    close(s);

    if (ifr.ifr_addr.sa_family != AF_INET) return;
    struct sockaddr_in sin;
    memcpy(&sin, &ifr.ifr_addr, sizeof(sin));
    uint32_t ip_h = ntohl(sin.sin_addr.s_addr);
    if (ip_h == 0u || (ip_h >> 24) == 127u) return;

    *out_wifi_state = KSHM_WIFI_UP;
    *out_ip_be32 = ip_h;
    snprintf(ip_str, 32, "%u.%u.%u.%u",
             (ip_h >> 24) & 0xFFu, (ip_h >> 16) & 0xFFu,
             (ip_h >> 8) & 0xFFu, ip_h & 0xFFu);
}

static uint32_t parse_ipv4_be32(const char *s) {
    struct in_addr a;
    if (!s || !*s) return 0u;
    if (inet_pton(AF_INET, s, &a) != 1) return 0u;
    return ntohl(a.s_addr);
}

static bool resolve_net_bin(const char *name, char out[256]) {
    if (g_net_bin_dir && g_net_bin_dir[0]) {
        snprintf(out, 256, "%s/%s", g_net_bin_dir, name);
        if (access(out, X_OK) == 0) return true;
    }
    static const char *const dirs[] = { "/usr/bin", "/usr/sbin", "/sbin", "/bin" };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(out, 256, "%s/%s", dirs[i], name);
        if (access(out, X_OK) == 0) return true;
    }
    return false;
}

static void rm_tree_shallow(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    char p[320];
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
        (void)unlink(p);
    }
    closedir(d);
    (void)rmdir(dir);
}

static void clean_net_tmp_files(void) {
    (void)unlink(WPA_CONF_PATH);
    (void)unlink(HOSTAPD_CONF_PATH);
    (void)unlink(UDHCPD_CONF_PATH);
    (void)unlink(UDHCPD_LEASES_PATH);
    (void)unlink(UDHCPC_SCRIPT_PATH);
    (void)unlink(NET_ENV_PATH);
    rm_tree_shallow(WPA_CTRL_DIR);
    rm_tree_shallow(HOSTAPD_CTRL_DIR);
}

static uint32_t encode_wait_status(int wst) {
    if (WIFEXITED(wst)) return (uint32_t)(WEXITSTATUS(wst) & 0x7Fu);
    if (WIFSIGNALED(wst)) return 0x80u | (uint32_t)(WTERMSIG(wst) & 0x7Fu);
    return 0xFFu;
}

/* R267 [H-1]: Explicit reap-verified kill helper; *out_reaped_ok is true ONLY when child
 * was genuinely reaped (r == pid or ECHILD) or no child existed! */
static uint32_t kill_and_reap_ms_ex(pid_t *pid_ptr, int *pipe_ptr, uint32_t *reaped,
                                    uint64_t grace_ms, bool *out_reaped_ok) {
    if (out_reaped_ok) *out_reaped_ok = true;
    if (pipe_ptr && *pipe_ptr >= 0) {
        close(*pipe_ptr);
        *pipe_ptr = -1;
    }
    if (!pid_ptr || *pid_ptr <= 0) return 0u;
    pid_t pid = *pid_ptr;
    int st = 0;
    pid_t r = waitpid(pid, &st, WNOHANG);
    if (r == 0) {
        (void)kill(pid, SIGTERM);
        uint64_t end = mono_ms() + grace_ms;
        while (mono_ms() < end) {
            r = waitpid(pid, &st, WNOHANG);
            if (r == pid || (r < 0 && errno == ECHILD)) break;
            usleep(10000);
        }
        if (r == 0) {
            (void)kill(pid, SIGKILL);
            do {
                r = waitpid(pid, &st, 0);
            } while (r < 0 && errno == EINTR);
        }
    }
    bool reaped_ok = (r == pid) || (r < 0 && errno == ECHILD);
    if (out_reaped_ok) *out_reaped_ok = reaped_ok;
    if (reaped_ok) {
        *pid_ptr = -1;
        if (reaped) (*reaped)++;
    }
    return (r == pid) ? encode_wait_status(st) : 0xFFu;
}

static uint32_t kill_and_reap_ms(pid_t *pid_ptr, int *pipe_ptr, uint32_t *reaped, uint64_t grace_ms) {
    return kill_and_reap_ms_ex(pid_ptr, pipe_ptr, reaped, grace_ms, NULL);
}

static uint32_t kill_and_reap(pid_t *pid_ptr, int *pipe_ptr, uint32_t *reaped) {
    return kill_and_reap_ms(pid_ptr, pipe_ptr, reaped, 800ULL);
}

static int run_cmd_capture(char *const argv[], char *out, size_t cap, uint64_t timeout_ms) {
    int p[2] = { -1, -1 };
    if (out && cap > 0) {
        out[0] = '\0';
        if (pipe2(p, O_CLOEXEC) != 0) return -1;
    }
    pid_t ch = fork();
    if (ch < 0) {
        if (p[0] >= 0) { close(p[0]); close(p[1]); }
        return -1;
    }
    if (ch == 0) {
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, 0); if (p[1] < 0) dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
        if (p[1] >= 0) { dup2(p[1], 1); close(p[0]); close(p[1]); }
        execv(argv[0], argv);
        _exit(127);
    }
    if (p[1] >= 0) close(p[1]);
    size_t used = 0;
    uint64_t end = mono_ms() + timeout_ms;
    int st = 0;
    bool done = false;
    while (mono_ms() < end) {
        if (p[0] >= 0) {
            struct pollfd pf = { .fd = p[0], .events = POLLIN };
            if (poll(&pf, 1, 20) > 0 && (pf.revents & POLLIN)) {
                if (used + 1 < cap) {
                    ssize_t n = read(p[0], out + used, cap - 1 - used);
                    if (n > 0) { used += (size_t)n; out[used] = '\0'; }
                }
            }
        } else {
            usleep(10000);
        }
        pid_t r = waitpid(ch, &st, WNOHANG);
        if (r == ch) { done = true; break; }
    }
    if (!done) {
        (void)kill(ch, SIGKILL);
        (void)waitpid(ch, &st, 0);
        if (p[0] >= 0) close(p[0]);
        return -2;
    }
    if (p[0] >= 0) {
        while (used + 1 < cap) {
            ssize_t n = read(p[0], out + used, cap - 1 - used);
            if (n <= 0) break;
            used += (size_t)n;
            out[used] = '\0';
        }
        close(p[0]);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int run_ip_cmd(const char *a1, const char *a2, const char *a3, const char *a4, const char *a5) {
    char ip_bin[256];
    if (!resolve_net_bin("ip", ip_bin)) return -1;
    char *argv[8];
    int n = 0;
    argv[n++] = ip_bin;
    if (a1) argv[n++] = (char *)a1;
    if (a2) argv[n++] = (char *)a2;
    if (a3) argv[n++] = (char *)a3;
    if (a4) argv[n++] = (char *)a4;
    if (a5) argv[n++] = (char *)a5;
    argv[n] = NULL;
    return run_cmd_capture(argv, NULL, 0, 2000ULL);
}

typedef struct {
    pid_t wpa_pid;
    pid_t hostapd_pid;
    pid_t udhcpd_pid;
    bool  managed_wlan0;
    bool  net_owned_by_kboot; /* R266 C-2: set ONLY when STA_JOIN / AP_START runs with ownership */
    bool  borrow_only;        /* R266 C-2: passive BORROW mode -> NEVER modify or down wlan0! */
} NetDaemons;

static bool stop_net_daemons(NetDaemons *nd, pid_t *sendd_pid, int *sendd_pipe,
                             uint32_t *reaped, bool down_wlan0, bool owner_down) {
    bool ok = true;
    bool r1 = true, r2 = true, r3 = true, r4 = true;
    kill_and_reap_ms_ex(sendd_pid, sendd_pipe, reaped, 250ULL, &r1);
    kill_and_reap_ms_ex(&nd->hostapd_pid, NULL, reaped, 250ULL, &r2);
    kill_and_reap_ms_ex(&nd->udhcpd_pid, NULL, reaped, 250ULL, &r3);
    kill_and_reap_ms_ex(&nd->wpa_pid, NULL, reaped, 250ULL, &r4);
    if (!r1 || !r2 || !r3 || !r4) ok = false;
    if ((sendd_pid && *sendd_pid > 0) || nd->hostapd_pid > 0 || nd->udhcpd_pid > 0 || nd->wpa_pid > 0) {
        ok = false;
    }
    /* R266 C-2/C-3 + R267 H-1: NEVER touch stock wlan0 in BORROW mode or without ownership!
     * Strictly verify tri-state wlan0 probe (never treat socket error -1 as DOWN=success!). */
    if (down_wlan0 && !nd->borrow_only && (nd->net_owned_by_kboot || owner_down)) {
        int ex = wlan0_exists_tri();
        if (ex < 0) {
            ok = false;
        } else if (ex == 1 || (g_net_bin_dir && g_net_bin_dir[0])) {
            int rc1 = run_ip_cmd("addr", "flush", "dev", "wlan0", NULL);
            int rc2 = run_ip_cmd("link", "set", "wlan0", "down", NULL);
            int up = wlan0_is_up_tri();
            if (rc1 != 0 || rc2 != 0 || up != 0) ok = false;
        }
    }
    if (ok) {
        nd->managed_wlan0 = false;
        nd->net_owned_by_kboot = false;
    }
    clean_net_tmp_files();
    return ok;
}

static bool write_text_file(const char *path, const char *content, mode_t mode) {
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, mode);
    if (fd < 0) return false;
    size_t len = strlen(content), off = 0;
    while (off < len) {
        ssize_t w = write(fd, content + off, len - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { close(fd); return false; }
        off += (size_t)w;
    }
    (void)fchmod(fd, mode);
    close(fd);
    return true;
}

static bool gen_random_psk(char out[16]) {
    static const char alpha[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    uint8_t rb[8];
    if (getrandom(rb, sizeof(rb), 0) != (ssize_t)sizeof(rb)) return false;
    for (int i = 0; i < 8; i++) out[i] = alpha[rb[i] % (sizeof(alpha) - 1u)];
    out[8] = '\0';
    return true;
}

static bool gen_random_hex_token(char out[16], size_t nbytes) {
    static const char hx[] = "0123456789abcdef";
    uint8_t rb[8];
    if (nbytes > 7u) nbytes = 7u;
    if (getrandom(rb, nbytes, 0) != (ssize_t)nbytes) return false;
    for (size_t i = 0; i < nbytes; i++) {
        out[i * 2]     = hx[(rb[i] >> 4) & 0xFu];
        out[i * 2 + 1] = hx[rb[i] & 0xFu];
    }
    out[nbytes * 2] = '\0';
    return true;
}

static void get_wlan0_suffix4(char out[5]) {
    int fd = open("/sys/class/net/wlan0/address", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        char buf[32];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n >= 17) {
            /* aa:bb:cc:dd:ee:ff -> EEFF */
            out[0] = (char)toupper((unsigned char)buf[12]);
            out[1] = (char)toupper((unsigned char)buf[13]);
            out[2] = (char)toupper((unsigned char)buf[15]);
            out[3] = (char)toupper((unsigned char)buf[16]);
            out[4] = '\0';
            if (isxdigit((unsigned char)out[0]) && isxdigit((unsigned char)out[1]) &&
                isxdigit((unsigned char)out[2]) && isxdigit((unsigned char)out[3])) return;
        }
    }
    char hx[16];
    if (gen_random_hex_token(hx, 2)) {
        for (int i = 0; i < 4; i++) out[i] = (char)toupper((unsigned char)hx[i]);
        out[4] = '\0';
    } else {
        memcpy(out, "5201", 5);
    }
}

static size_t next_ws_tok(const char **pp, char *out, size_t cap) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    size_t n = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    *pp = p;
    return n;
}

/* Parse /tmp/konestra/udhcpd.leases (BusyBox binary format OR plain text IP lines)
 * plus /proc/net/arp fallback to detect first leased AP client IP.
 */
static uint32_t poll_ap_dhcp_leases(char client_ip_out[20]) {
    client_ip_out[0] = '\0';
    uint32_t count = 0;

    int fd = open(UDHCPD_LEASES_PATH, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        uint8_t buf[2048];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            /* First check plain-text lease lines ("192.168.42.10 ..." or "127.0.0.1 ...") */
            bool looks_ascii = true;
            for (ssize_t i = 0; i < n; i++) {
                uint8_t c = buf[i];
                if (c != '\n' && c != '\r' && c != '\t' && (c < 0x20u || c > 0x7Eu)) {
                    looks_ascii = false;
                    break;
                }
            }
            if (looks_ascii) {
                char *p = (char *)buf;
                while (*p) {
                    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
                    if (!*p) break;
                    char tok[32];
                    size_t tl = 0;
                    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && tl + 1 < sizeof(tok)) {
                        tok[tl++] = *p++;
                    }
                    tok[tl] = '\0';
                    while (*p && *p != '\n') p++;
                    if (parse_ipv4_be32(tok) != 0u) {
                        if (!client_ip_out[0]) snprintf(client_ip_out, 20, "%.19s", tok);
                        count++;
                    }
                }
            } else if (n >= 8 + 36) {
                /* BusyBox udhcpd binary lease file: int64_t written_at + N * 36 B dyn_lease
                 * struct dyn_lease { uint32_t expires; uint32_t lease_nip; uint8_t mac[6]; char host[20]; uint8_t pad[2]; }
                 */
                for (ssize_t off = 8; off + 36 <= n; off += 36) {
                    uint32_t nip = 0;
                    memcpy(&nip, buf + off + 4, 4);
                    if (nip != 0u) {
                        struct in_addr a = { .s_addr = nip };
                        char ipb[20];
                        if (inet_ntop(AF_INET, &a, ipb, sizeof(ipb))) {
                            if (!client_ip_out[0]) snprintf(client_ip_out, 20, "%.19s", ipb);
                            count++;
                        }
                    }
                }
            }
        }
    }

    if (count == 0) {
        /* Fallback: scan /proc/net/arp for 192.168.42.* active neighbors */
        FILE *fp = fopen("/proc/net/arp", "r");
        if (fp) {
            char line[256];
            if (fgets(line, sizeof(line), fp)) { /* skip header */ }
            while (fgets(line, sizeof(line), fp)) {
                char ipb[32], hw[16], flags[16];
                const char *lp = line;
                if (next_ws_tok(&lp, ipb, sizeof(ipb)) > 0 &&
                    next_ws_tok(&lp, hw, sizeof(hw)) > 0 &&
                    next_ws_tok(&lp, flags, sizeof(flags)) > 0) {
                    if (!strncmp(ipb, "192.168.42.", 11) && strcmp(ipb, "192.168.42.1") != 0 &&
                        strcmp(flags, "0x0") != 0) {
                        if (!client_ip_out[0]) snprintf(client_ip_out, 20, "%.19s", ipb);
                        count++;
                    }
                }
            }
            fclose(fp);
        }
    }
    return count;
}

static void parse_net_env(char ip_out[32], char gw_out[20]) {
    ip_out[0] = '\0';
    gw_out[0] = '\0';
    FILE *fp = fopen(NET_ENV_PATH, "r");
    if (!fp) return;
    char line[128];
    while (fgets(line, sizeof(line), fp)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        if (!strncmp(line, "IP=", 3)) snprintf(ip_out, 32, "%.31s", line + 3);
        else if (!strncmp(line, "GW=", 3)) {
            char *sp = strchr(line + 3, ' ');
            if (sp) *sp = '\0';
            snprintf(gw_out, 20, "%.19s", line + 3);
        }
    }
    fclose(fp);
}

static bool poll_ctrl_interrupt(volatile kshm_rtos_ctrl_t *ctrl_shm,
                                volatile kshm_linux_stat_t *stat_shm,
                                uint32_t cur_seq, bool use_civac,
                                uint64_t *last_rtos_hb, uint64_t *last_rtos_hb_ms,
                                uint64_t *last_linux_hb_ms, uint64_t watchdog_ms,
                                bool *out_watchdog_expired) {
    if (g_sigterm) return true;
    if (use_civac) el0_dc_civac((const void *)ctrl_shm, sizeof(*ctrl_shm));
    __sync_synchronize();
    uint32_t cmd = ctrl_shm->cmd;
    uint32_t seq = ctrl_shm->seq;
    uint64_t rhb = ctrl_shm->rtos_hb;
    uint64_t now = mono_ms();
    if (rhb != *last_rtos_hb) {
        *last_rtos_hb = rhb;
        *last_rtos_hb_ms = now;
    }
    if (now - *last_linux_hb_ms >= 100ULL) {
        stat_shm->linux_hb = now;
        __sync_synchronize();
        el0_dc_cvac((const void *)stat_shm, sizeof(*stat_shm));
        *last_linux_hb_ms = now;
    }
    if (watchdog_ms > 0 && now - *last_rtos_hb_ms >= watchdog_ms) {
        *out_watchdog_expired = true;
        return true;
    }
    if ((cmd == KSHM_CMD_SESS_ABORT || cmd == KSHM_CMD_DAEMON_EXIT || cmd == KSHM_CMD_NET_DOWN) &&
        seq != cur_seq) {
        return true;
    }
    return false;
}

enum banner_result {
    BANNER_OK          = 0,
    BANNER_FAIL        = 1,
    BANNER_INTERRUPTED = 2,
    BANNER_WATCHDOG    = 3
};

static enum banner_result parse_webdrop_banner(int fd, kshm_out_t *out,
                                               volatile kshm_rtos_ctrl_t *ctrl_shm,
                                               volatile kshm_linux_stat_t *stat_shm,
                                               uint32_t cur_seq, bool use_civac,
                                               uint64_t *last_rtos_hb, uint64_t *last_rtos_hb_ms,
                                               uint64_t *last_linux_hb_ms, uint64_t watchdog_ms) {
    char buf[4096];
    size_t used = 0;
    uint64_t deadline = mono_ms() + 15000ULL;
    while (used < sizeof(buf) - 1 && mono_ms() < deadline) {
        bool wd_exp = false;
        if (poll_ctrl_interrupt(ctrl_shm, stat_shm, cur_seq, use_civac,
                                last_rtos_hb, last_rtos_hb_ms, last_linux_hb_ms,
                                watchdog_ms, &wd_exp)) {
            return wd_exp ? BANNER_WATCHDOG : BANNER_INTERRUPTED;
        }
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 50);
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) continue;
        ssize_t n = read(fd, buf + used, sizeof(buf) - 1 - used);
        if (n <= 0) break;
        used += (size_t)n;
        buf[used] = '\0';
        char *url_pos = strstr(buf, "\nURL ");
        if (url_pos && strchr(url_pos + 1, '\n')) break;
    }
    buf[used] = '\0';
    char *line = buf;
    if (strncmp(line, "PIN ", 4) != 0) return BANNER_FAIL;
    char *nl = strchr(line, '\n');
    if (!nl) return BANNER_FAIL;
    size_t plen = (size_t)(nl - (line + 4));
    if (plen < 4 || plen >= sizeof(out->pin)) return BANNER_FAIL;
    memcpy(out->pin, line + 4, plen);
    out->pin[plen] = '\0';
    line = nl + 1;

    size_t qr_idx = 0;
    for (int y = -4; y < 29; y++) {
        nl = strchr(line, '\n');
        if (!nl) return BANNER_FAIL;
        size_t llen = (size_t)(nl - line);
        if (llen != 66) return BANNER_FAIL;
        if (y >= 0 && y < 25) {
            for (int x = 0; x < 25; x++) {
                char a = line[(x + 4) * 2];
                char b = line[(x + 4) * 2 + 1];
                if (a != b || (a != ' ' && a != '#')) return BANNER_FAIL;
                out->qr_rows[qr_idx++] = (a == '#') ? '1' : '0';
            }
        }
        line = nl + 1;
    }
    out->qr_len = (uint32_t)qr_idx;
    if (strncmp(line, "URL ", 4) != 0) return BANNER_FAIL;
    nl = strchr(line, '\n');
    if (!nl) return BANNER_FAIL;
    size_t ulen = (size_t)(nl - (line + 4));
    if (ulen == 0 || ulen >= sizeof(out->url)) return BANNER_FAIL;
    memcpy(out->url, line + 4, ulen);
    out->url[ulen] = '\0';
    return BANNER_OK;
}

/* Spawn hostapd with given band ('a' = 5GHz VHT80, 'g' = 2.4GHz ch6) and verify alive for 500 ms. */
static bool start_hostapd_band(NetDaemons *nd, const char *hostapd_bin, const char *ssid,
                               const char *psk, bool try_5g, uint32_t *reaped) {
    char conf[1024];
    (void)mkdir(HOSTAPD_CTRL_DIR, 0700);
    if (try_5g) {
        snprintf(conf, sizeof(conf),
                 "interface=wlan0\n"
                 "driver=nl80211\n"
                 "ctrl_interface=%s\n"
                 "ssid=%s\n"
                 "hw_mode=a\n"
                 "channel=36\n"
                 "ieee80211n=1\n"
                 "ieee80211ac=1\n"
                 "vht_oper_chwidth=1\n"
                 "vht_oper_centr_freq_seg0_idx=42\n"
                 "wmm_enabled=1\n"
                 "wpa=2\n"
                 "wpa_passphrase=%s\n"
                 "wpa_key_mgmt=WPA-PSK\n"
                 "rsn_pairwise=CCMP\n",
                 HOSTAPD_CTRL_DIR, ssid, psk);
    } else {
        snprintf(conf, sizeof(conf),
                 "interface=wlan0\n"
                 "driver=nl80211\n"
                 "ctrl_interface=%s\n"
                 "ssid=%s\n"
                 "hw_mode=g\n"
                 "channel=6\n"
                 "ieee80211n=1\n"
                 "wmm_enabled=1\n"
                 "wpa=2\n"
                 "wpa_passphrase=%s\n"
                 "wpa_key_mgmt=WPA-PSK\n"
                 "rsn_pairwise=CCMP\n",
                 HOSTAPD_CTRL_DIR, ssid, psk);
    }
    if (!write_text_file(HOSTAPD_CONF_PATH, conf, 0600)) return false;

    int out_p[2] = { -1, -1 };
    if (pipe2(out_p, O_CLOEXEC) != 0) return false;
    pid_t ch = fork();
    if (ch < 0) { close(out_p[0]); close(out_p[1]); return false; }
    if (ch == 0) {
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) { dup2(dn, 0); if (dn > 2) close(dn); }
        dup2(out_p[1], 1);
        dup2(out_p[1], 2);
        close(out_p[0]);
        close(out_p[1]);
        execl(hostapd_bin, hostapd_bin, HOSTAPD_CONF_PATH, (char *)NULL);
        _exit(127);
    }
    close(out_p[1]);
    nd->hostapd_pid = ch;

    /* Monitor stdout for up to 500 ms for AP-ENABLED vs NO-IR / failure / early exit */
    char logbuf[2048];
    size_t used = 0;
    logbuf[0] = '\0';
    bool enabled = false, failed = false;
    uint64_t end = mono_ms() + 500ULL;
    while (mono_ms() < end) {
        struct pollfd pf = { .fd = out_p[0], .events = POLLIN };
        int pr = poll(&pf, 1, 25);
        if (pr > 0 && (pf.revents & POLLIN) && used + 1 < sizeof(logbuf)) {
            ssize_t n = read(out_p[0], logbuf + used, sizeof(logbuf) - 1 - used);
            if (n > 0) {
                used += (size_t)n;
                logbuf[used] = '\0';
                if (strstr(logbuf, "AP-ENABLED") != NULL) { enabled = true; break; }
                if (strstr(logbuf, "NO-IR") != NULL || strstr(logbuf, "AP-DISABLED") != NULL ||
                    strstr(logbuf, "Could not set channel") != NULL ||
                    strstr(logbuf, "Interface initialization failed") != NULL) {
                    failed = true;
                    break;
                }
            }
        }
        int wst = 0;
        if (waitpid(ch, &wst, WNOHANG) == ch) {
            nd->hostapd_pid = -1;
            if (reaped) (*reaped)++;
            failed = true;
            break;
        }
    }
    close(out_p[0]);
    if (failed) {
        kill_and_reap_ms(&nd->hostapd_pid, NULL, reaped, 250ULL);
        return false;
    }
    if (enabled) return true;
    /* Still alive after 500 ms without errors: double-check process did not die */
    int wst = 0;
    if (waitpid(ch, &wst, WNOHANG) == ch) {
        nd->hostapd_pid = -1;
        if (reaped) (*reaped)++;
        return false;
    }
    return true;
}

/* R267 [C-4]: Strict release-ordered ACK publication:
 *   1. Write ALL out_shm + stat_shm payload fields EXCEPT ack_seq.
 *   2. Flush cache (dc cvac) + full memory barrier (dmb sy / __sync_synchronize).
 *   3. Write stat_shm->ack_seq STRICTLY LAST + full barrier + dc cvac!
 */
static void publish_stat(volatile kshm_linux_stat_t *stat_shm, kshm_out_t *out_shm,
                         const kshm_linux_stat_t *local) {
    el0_dc_cvac(out_shm, sizeof(*out_shm));
    stat_shm->magic      = local->magic;
    stat_shm->version    = local->version;
    stat_shm->state      = local->state;
    stat_shm->session_id = local->session_id;
    stat_shm->err_code   = local->err_code;
    stat_shm->bytes_rx   = local->bytes_rx;
    stat_shm->bytes_tx   = local->bytes_tx;
    stat_shm->linux_hb   = mono_ms();
    stat_shm->pid        = local->pid;
    stat_shm->sendd_pid  = local->sendd_pid;
    stat_shm->vm_rss_kb  = local->vm_rss_kb;
    stat_shm->vm_hwm_kb  = local->vm_hwm_kb;
#ifdef __aarch64__
    __asm__ volatile("dmb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
    el0_dc_cvac((const void *)stat_shm, sizeof(*stat_shm));
#ifdef __aarch64__
    __asm__ volatile("dmb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
    stat_shm->ack_seq    = local->ack_seq;
#ifdef __aarch64__
    __asm__ volatile("dmb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
    el0_dc_cvac((const void *)stat_shm, sizeof(*stat_shm));
}

static void cleanup_and_exit(uint8_t *base, int mfd, int lock_fd, const char *lock_path,
                             bool remove_shared_files, int *stage_fd, pid_t *sendd_pid,
                             int *sendd_pipe, NetDaemons *nd,
                             volatile kshm_linux_stat_t *stat_shm,
                             kshm_out_t *out_shm, kshm_linux_stat_t *st,
                             uint32_t ack_seq, int32_t err_code, const char *msg) {
    if (stage_fd && *stage_fd >= 0) { close(*stage_fd); *stage_fd = -1; }
    (void)stop_net_daemons(nd, sendd_pid, sendd_pipe, &out_shm->zombies_reaped,
                           nd->net_owned_by_kboot && !nd->borrow_only, false);
    st->sendd_pid = 0;
    if (remove_shared_files && lock_fd >= 0) {
        (void)unlink(SENDD_BIN);
        (void)unlink(KBOOT_BIN);
        if (lock_path) (void)unlink(lock_path);
        (void)rmdir(KONESTRA_DIR);
    }
    out_shm->tmp_files_left = count_leaked_tmp_files();
    sample_mem(-1, st, out_shm);
    st->err_code = err_code;
    st->state = KSHM_STATE_EXITED;
    st->ack_seq = ack_seq;
    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "%s", msg);
    publish_stat(stat_shm, out_shm, st);
    munmap(base, KSHM_TOTAL_SIZE);
    close(mfd);
    if (lock_fd >= 0) close(lock_fd);
}

static uint64_t parse_u64(const char *s) {
    uint64_t v = 0;
    if (!s || !*s) return 0;
    int base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    for (; *s; s++) {
        uint64_t d;
        if (*s >= '0' && *s <= '9') d = (uint64_t)(*s - '0');
        else if (base == 16 && *s >= 'a' && *s <= 'f') d = (uint64_t)(*s - 'a' + 10);
        else if (base == 16 && *s >= 'A' && *s <= 'F') d = (uint64_t)(*s - 'A' + 10);
        else break;
        v = v * (uint64_t)base + d;
    }
    return v;
}

static void parse_discover_output(const char *buf, kshm_out_t *out,
                                  char peer_certs[KSHM_MAX_PEERS][65]) {
    out->peer_count = 0;
    memset(out->peers, 0, sizeof(out->peers));
    if (peer_certs) memset(peer_certs, 0, KSHM_MAX_PEERS * 65);
    const char *p = buf;
    while (*p && out->peer_count < KSHM_MAX_PEERS) {
        const char *nl = strchr(p, '\n');
        size_t llen = nl ? (size_t)(nl - p) : strlen(p);
        if (llen > 6 && !strncmp(p, "FOUND ", 6)) {
            char line[256];
            if (llen >= sizeof(line)) llen = sizeof(line) - 1;
            memcpy(line, p, llen);
            line[llen] = '\0';
            char ipb[32], portb[16], proto[16], fp[129], alias[32], model[24];
            const char *lp = line + 6;
            bool ok_ip = next_ws_tok(&lp, ipb, sizeof(ipb)) > 0;
            bool ok_pt = next_ws_tok(&lp, portb, sizeof(portb)) > 0;
            bool ok_pr = next_ws_tok(&lp, proto, sizeof(proto)) > 0;
            bool ok_fp = next_ws_tok(&lp, fp, sizeof(fp)) > 0;
            bool ok_al = next_ws_tok(&lp, alias, sizeof(alias)) > 0;
            bool ok_md = next_ws_tok(&lp, model, sizeof(model)) > 0;
            unsigned pnum = (unsigned)parse_u64(portb);
            if (ok_ip && ok_pt && ok_pr && ok_fp && pnum > 0 && pnum <= 65535u) {
                uint32_t ip_be = parse_ipv4_be32(ipb);
                if (ip_be != 0u) {
                    bool dup = false;
                    for (uint32_t i = 0; i < out->peer_count; i++) {
                        if (out->peers[i].ip_be32 == ip_be && out->peers[i].port == (uint16_t)pnum) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        uint32_t idx = out->peer_count++;
                        kshm_peer_t *pr = &out->peers[idx];
                        pr->ip_be32 = ip_be;
                        pr->port = (uint16_t)pnum;
                        pr->is_https = (!strcmp(proto, "https")) ? 1u : 0u;
                        snprintf(pr->fp_prefix, sizeof(pr->fp_prefix), "%.15s", fp);
                        snprintf(pr->alias, sizeof(pr->alias), "%.23s", ok_al ? alias : ipb);
                        snprintf(pr->model, sizeof(pr->model), "%.15s", ok_md ? model : "LocalSend");
                        if (peer_certs && pr->is_https && strlen(fp) == 64 &&
                            strspn(fp, "0123456789abcdefABCDEF") == 64) {
                            memcpy(peer_certs[idx], fp, 65);
                        }
                    }
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    uint64_t shm_offset = parse_u64(argv[1]);
    bool foreground = false;
    const char *shm_file = NULL;
    const char *lock_path = DEFAULT_LOCK_PATH;
    bool watchdog_set = false;
    bool sim_stale_coh = false;
    uint64_t watchdog_ms = DEFAULT_WATCHDOG_MS;
    g_net_bin_dir = getenv("KONESTRA_NET_BIN_DIR");
    g_sendd_override = getenv("KONESTRA_SENDD_BIN");
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--foreground")) foreground = true;
        else if (!strcmp(argv[i], "--shm-file") && i + 1 < argc) shm_file = argv[++i];
        else if (!strcmp(argv[i], "--lock-file") && i + 1 < argc) lock_path = argv[++i];
        else if (!strcmp(argv[i], "--net-bin-dir") && i + 1 < argc) g_net_bin_dir = argv[++i];
        else if (!strcmp(argv[i], "--sendd-bin") && i + 1 < argc) g_sendd_override = argv[++i];
        else if (!strcmp(argv[i], "--sim-stale-coh")) sim_stale_coh = true;
        else if (!strcmp(argv[i], "--watchdog-ms") && i + 1 < argc) {
            watchdog_ms = parse_u64(argv[++i]);
            watchdog_set = true;
        }
    }
    if (!shm_file) sim_stale_coh = false;
    if (shm_file && !watchdog_set) watchdog_ms = 0ULL;

    signal(SIGPIPE, SIG_IGN);
    struct sigaction tsa;
    memset(&tsa, 0, sizeof(tsa));
    tsa.sa_handler = sigterm_handler;
    sigemptyset(&tsa.sa_mask);
    sigaction(SIGTERM, &tsa, NULL);

    if (!foreground) detach_daemon();

    int lock_fd = acquire_instance_lock(lock_path);
    if (lock_fd < 0) return 26;

    g_el0_cache_ok = probe_el0_cache_ops() || sim_stale_coh;

    uint64_t phys_base = 0, region_size = 0;
    int mfd = -1;
    uint8_t *base = NULL;

    if (shm_file) {
        mfd = open(shm_file, O_RDWR | O_CLOEXEC);
        if (mfd < 0) { close(lock_fd); return 20; }
        base = mmap(NULL, KSHM_TOTAL_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, (off_t)shm_offset);
        if (base == MAP_FAILED) { close(mfd); close(lock_fd); return 21; }
        phys_base = 0;
        region_size = KSHM_TOTAL_SIZE;
    } else {
        mfd = open("/dev/oscom_memhelper", O_RDWR | O_SYNC | O_CLOEXEC);
        if (mfd < 0) { close(lock_fd); return 22; }
        oscom_memhelper_req_t req;
        memset(&req, 0, sizeof(req));
        memcpy(req.name, "share_mem", 9);
        if (ioctl(mfd, OSCOM_MEMHELPER_IOCTL_GET_ADDR, &req) != 0) {
            close(mfd); close(lock_fd); return 23;
        }
        if ((shm_offset & 0xFFFu) != 0 || shm_offset + KSHM_TOTAL_SIZE > req.size) {
            close(mfd); close(lock_fd); return 24;
        }
        phys_base = req.phys_addr;
        region_size = req.size;
        base = mmap(NULL, KSHM_TOTAL_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
                    mfd, (off_t)(req.phys_addr + shm_offset));
        if (base == MAP_FAILED) { close(mfd); close(lock_fd); return 25; }
    }

    volatile kshm_rtos_ctrl_t  *ctrl_shm = (volatile kshm_rtos_ctrl_t *)(base + KSHM_CTRL_OFF);
    volatile kshm_linux_stat_t *stat_shm = (volatile kshm_linux_stat_t *)(base + KSHM_STAT_OFF);
    const kshm_meta_t          *meta_shm = (const kshm_meta_t *)(base + KSHM_META_OFF);
    kshm_out_t                 *out_shm  = (kshm_out_t *)(base + KSHM_OUT_OFF);
    const uint8_t              *ring_shm = (const uint8_t *)(base + KSHM_RING_OFF);

    memset(out_shm, 0, sizeof(*out_shm));
    out_shm->memhelper_phys = phys_base;
    out_shm->memhelper_size = region_size;
    out_shm->el0_cache_ok = g_el0_cache_ok ? 1u : 0u;
    query_wlan0(&out_shm->wifi_state, &out_shm->wlan_ip_be32, out_shm->wlan_ip_str);

    kshm_linux_stat_t st;
    memset(&st, 0, sizeof(st));
    st.magic = KSHM_STAT_MAGIC;
    st.version = KSHM_VERSION;
    st.state = KSHM_STATE_IDLE;
    st.pid = (uint32_t)getpid();
    sample_mem(-1, &st, out_shm);
    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
             "kboot phase1 ready el0_cache=%u wifi=%u", out_shm->el0_cache_ok, out_shm->wifi_state);
    publish_stat(stat_shm, out_shm, &st);

    uint32_t last_ack = 0;
    uint32_t last_sess = 0;
    bool coh_passed = false;
    bool coh_used_civac = false;
    bool seen_first_cmd = false;
    uint32_t coh_rounds_ok = 0;
    uint8_t sim_prev_ring[64];
    bool sim_has_prev = false;

    int stage_fd = -1;
    char stage_path[128] = {0};
    char stage_expect_sha[65] = {0};
    uint64_t stage_expect_size = 0;
    uint64_t stage_written = 0;
    kshm_sha256_ctx stage_sha;

    pid_t sendd_pid = -1;
    int sendd_pipe = -1;
    int replay_parent = -1;
    uint64_t sess_expect_size = 0;
    uint64_t sess_sent = 0;
    uint64_t sess_ttl_ms = 300000ULL;

    NetDaemons nd = { -1, -1, -1, false, false, false };
    char discovered_certs[KSHM_MAX_PEERS][65];
    memset(discovered_certs, 0, sizeof(discovered_certs));

    uint64_t last_hb = mono_ms();
    uint64_t last_rtos_hb_val = ctrl_shm->rtos_hb;
    uint64_t last_rtos_hb_ms = last_hb;

    const char *sendd_exe = (g_sendd_override && g_sendd_override[0]) ? g_sendd_override : SENDD_BIN;

    for (;;) {
        if (g_sigterm) {
            if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
            cleanup_and_exit(base, mfd, lock_fd, lock_path, false,
                             &stage_fd, &sendd_pid, &sendd_pipe, &nd,
                             stat_shm, out_shm, &st, last_ack, KSHM_ERR_ABORTED,
                             "kboot sigterm handoff");
            return 0;
        }

        uint32_t raw_seq = ctrl_shm->seq;
        uint64_t raw_hb  = ctrl_shm->rtos_hb;
        if (coh_used_civac || !coh_passed) {
            el0_dc_civac((const void *)ctrl_shm, sizeof(*ctrl_shm));
        }
        __sync_synchronize();
        kshm_rtos_ctrl_t c;
        memcpy(&c, (const void *)ctrl_shm, sizeof(c));
        __sync_synchronize();
        if (seen_first_cmd && !coh_used_civac && g_el0_cache_ok &&
            (c.seq != raw_seq || c.rtos_hb != raw_hb)) {
            coh_used_civac = true;
        }

        uint64_t now = mono_ms();
        if (c.rtos_hb != last_rtos_hb_val) {
            last_rtos_hb_val = c.rtos_hb;
            last_rtos_hb_ms = now;
        }
        if (now - last_hb >= 100ULL) {
            stat_shm->linux_hb = now;
            __sync_synchronize();
            el0_dc_cvac((const void *)stat_shm, sizeof(*stat_shm));
            last_hb = now;
        }
        if (watchdog_ms > 0 && now - last_rtos_hb_ms >= watchdog_ms) {
            if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
            cleanup_and_exit(base, mfd, lock_fd, lock_path, true,
                             &stage_fd, &sendd_pid, &sendd_pipe, &nd,
                             stat_shm, out_shm, &st, last_ack, KSHM_ERR_WATCHDOG,
                             "kboot watchdog timeout exit");
            return 0;
        }

        if (c.magic != KSHM_CTRL_MAGIC || c.cmd == KSHM_CMD_NONE || c.seq == last_ack) {
            usleep(1000);
            continue;
        }

        seen_first_cmd = true;
        last_rtos_hb_ms = now;

        int verr = kshm_validate_ctrl(&c, last_ack, last_sess);
        if (verr != KSHM_OK) {
            st.err_code = verr;
            st.state = KSHM_STATE_ERROR;
            st.ack_seq = c.seq;
            last_ack = c.seq;
            snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "validate err %d", verr);
            publish_stat(stat_shm, out_shm, &st);
            continue;
        }

        st.err_code = KSHM_OK;

        if (c.cmd == KSHM_CMD_COH_PING) {
            uint32_t round = c.flags & KSHM_COH_ROUND_MASK;
            if ((c.flags & KSHM_COH_FLAG_FORCE_CIVAC) && g_el0_cache_ok) {
                coh_used_civac = true;
            }
            const uint8_t *src = ring_shm + c.data_off;
            uint8_t blk[64];
            if (coh_used_civac) {
                el0_dc_civac(src, 64);
                __sync_synchronize();
                memcpy(blk, src, 64);
            } else if (sim_stale_coh && sim_has_prev) {
                memcpy(blk, sim_prev_ring, 64);
            } else {
                __sync_synchronize();
                memcpy(blk, src, 64);
            }
            uint32_t crc = kshm_crc32(blk, 64);
            if (crc != c.chunk_crc32 && g_el0_cache_ok && !coh_used_civac) {
                el0_dc_civac(src, 64);
                __sync_synchronize();
                memcpy(blk, src, 64);
                crc = kshm_crc32(blk, 64);
                if (crc == c.chunk_crc32) coh_used_civac = true;
            }
            if (crc != c.chunk_crc32) {
                out_shm->coh_err++;
                out_shm->coh_mode = KSHM_COH_FAIL;
                coh_passed = false;
                coh_rounds_ok = 0;
                out_shm->coh_rounds = 0;
                st.err_code = KSHM_ERR_COH_FAIL;
                st.state = KSHM_STATE_ERROR;
                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                         "coh fail round=%u err=%u", round, out_shm->coh_err);
            } else {
                if (sim_stale_coh) {
                    memcpy(sim_prev_ring, blk, 64);
                    sim_has_prev = true;
                }
                if (round == 0u) coh_rounds_ok = 0;
                uint8_t echo[64];
                kshm_coh_transform(blk, echo, round);
                memcpy(out_shm->coh_echo, echo, 64);
                out_shm->coh_echo_crc = kshm_crc32(echo, 64);
                coh_rounds_ok++;
                out_shm->coh_rounds = coh_rounds_ok;
                out_shm->coh_mode = coh_used_civac ? KSHM_COH_EL0_CIVAC : KSHM_COH_WB_DIRECT;
                if (coh_rounds_ok >= KSHM_COH_REQUIRED_ROUNDS) coh_passed = true;
                st.state = KSHM_STATE_IDLE;
                if (coh_rounds_ok == KSHM_COH_REQUIRED_ROUNDS) {
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                             "coh ok rounds=%u mode=%u", coh_rounds_ok, out_shm->coh_mode);
                }
            }
        } else if (c.cmd == KSHM_CMD_WIFI_QUERY) {
            if (c.flags & KSHM_META_FLAG_BORROW_ONLY) nd.borrow_only = true;
            out_shm->wlan0_present = wlan0_exists() ? 1u : 0u;
            query_wlan0(&out_shm->wifi_state, &out_shm->wlan_ip_be32, out_shm->wlan_ip_str);
            if (nd.borrow_only && out_shm->wifi_state==KSHM_WIFI_UP)
                borrowed_ssid(out_shm->ap_ssid,sizeof out_shm->ap_ssid);
            st.state = (out_shm->wifi_state == KSHM_WIFI_UP) ? KSHM_STATE_IDLE : KSHM_STATE_NO_WIFI;
            snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                     "wifi=%u present=%u ip=%s", out_shm->wifi_state, out_shm->wlan0_present,
                     out_shm->wlan_ip_str[0] ? out_shm->wlan_ip_str : "none");
        } else if (c.cmd == KSHM_CMD_WIFI_STA_JOIN) {
            if (!coh_passed) {
                st.err_code = KSHM_ERR_COH_REQUIRED;
                st.state = KSHM_STATE_ERROR;
            } else {
                if (coh_used_civac) el0_dc_civac(meta_shm, sizeof(*meta_shm));
                if (nd.borrow_only || (meta_shm->flags & KSHM_META_FLAG_BORROW_ONLY) ||
                    (c.flags & KSHM_META_FLAG_BORROW_ONLY)) {
                    nd.borrow_only = true;
                    st.err_code = KSHM_ERR_BAD_STATE;
                    st.state = KSHM_STATE_ERROR;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                             "reject STA_JOIN in BORROW mode");
                } else {
                (void)stop_net_daemons(&nd, &sendd_pid, &sendd_pipe, &out_shm->zombies_reaped, false, false);
                uint8_t ncnt = meta_shm->sta_net_count;
                if (ncnt > KSHM_MAX_STA_NETS) ncnt = KSHM_MAX_STA_NETS;
                uint32_t tmo_ms = meta_shm->sta_timeout_ms;
                if (tmo_ms < 500u || tmo_ms > 15000u) tmo_ms = 2500u;

                char wpa_bin[256], wpa_cli_bin[256], udhcpc_bin[256];
                bool has_bins = resolve_net_bin("wpa_supplicant", wpa_bin) &&
                                resolve_net_bin("wpa_cli", wpa_cli_bin) &&
                                resolve_net_bin("udhcpc", udhcpc_bin);
                if (ncnt == 0u || !has_bins) {
                    st.state = KSHM_STATE_STA_MISS;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                             "sta skip ncnt=%u bins=%d", ncnt, has_bins ? 1 : 0);
                } else {
                    (void)mkdir(KONESTRA_DIR, 0700);
                    (void)mkdir(WPA_CTRL_DIR, 0700);
                    char conf[1536];
                    int off = snprintf(conf, sizeof(conf),
                                       "ctrl_interface=%s\nap_scan=1\np2p_disabled=1\n", WPA_CTRL_DIR);
                    unsigned written_nets = 0;
                    for (uint8_t i = 0; i < ncnt && off > 0 && (size_t)off + 180 < sizeof(conf); i++) {
                        char ss[37], pk[69];
                        memcpy(ss, meta_shm->sta_nets[i].ssid, 36); ss[36] = '\0';
                        memcpy(pk, meta_shm->sta_nets[i].psk, 68);  pk[68] = '\0';
                        if (!safe_wifi_str(ss, 32) || !safe_wifi_str(pk, 63)) continue;
                        off += snprintf(conf + off, sizeof(conf) - (size_t)off,
                                        "network={\n\tssid=\"%s\"\n\tpsk=\"%s\"\n"
                                        "\tpriority=%u\n\tscan_ssid=1\n}\n",
                                        ss, pk, meta_shm->sta_nets[i].priority);
                        written_nets++;
                    }
                    if (written_nets == 0u || !write_text_file(WPA_CONF_PATH, conf, 0600)) {
                        st.state = KSHM_STATE_STA_MISS;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "sta bad cfg");
                    } else {
                        nd.net_owned_by_kboot = true;
                        (void)run_ip_cmd("link", "set", "wlan0", "up", NULL);
                        pid_t ch = fork();
                        if (ch == 0) {
                            int dn = open("/dev/null", O_RDWR);
                            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
                            execl(wpa_bin, wpa_bin, "-Dnl80211", "-iwlan0", "-c", WPA_CONF_PATH, (char *)NULL);
                            _exit(127);
                        }
                        if (ch < 0) {
                            st.state = KSHM_STATE_STA_MISS;
                        } else {
                            nd.wpa_pid = ch;
                            nd.managed_wlan0 = true;
                            bool completed = false;
                            uint64_t end = mono_ms() + tmo_ms;
                            char sbuf[1024];
                            while (mono_ms() < end) {
                                bool wd_exp = false;
                                if (poll_ctrl_interrupt(ctrl_shm, stat_shm, c.seq, coh_used_civac,
                                                        &last_rtos_hb_val, &last_rtos_hb_ms, &last_hb,
                                                        watchdog_ms, &wd_exp)) {
                                    break;
                                }
                                int wst = 0;
                                if (waitpid(ch, &wst, WNOHANG) == ch) {
                                    nd.wpa_pid = -1;
                                    out_shm->zombies_reaped++;
                                    break;
                                }
                                char *cli_argv[] = { wpa_cli_bin, "-p", WPA_CTRL_DIR, "-i", "wlan0", "status", NULL };
                                if (run_cmd_capture(cli_argv, sbuf, sizeof(sbuf), 400ULL) == 0 &&
                                    strstr(sbuf, "wpa_state=COMPLETED") != NULL) {
                                    completed = true;
                                    break;
                                }
                                usleep(100000);
                            }
                            if (completed) {
                                const char *script =
                                    "#!/bin/sh\n"
                                    "case \"$1\" in\n"
                                    "  bound|renew)\n"
                                    "    ip addr flush dev \"$interface\" 2>/dev/null\n"
                                    "    ip addr add \"$ip/${mask:-24}\" dev \"$interface\" 2>/dev/null\n"
                                    "    ip link set \"$interface\" up 2>/dev/null\n"
                                    "    if [ -n \"$router\" ]; then\n"
                                    "      for r in $router; do ip route replace default via \"$r\" dev \"$interface\" 2>/dev/null; break; done\n"
                                    "    fi\n"
                                    "    printf 'IP=%s\\nGW=%s\\n' \"$ip\" \"$router\" > " NET_ENV_PATH "\n"
                                    "    ;;\n"
                                    "esac\n";
                                (void)write_text_file(UDHCPC_SCRIPT_PATH, script, 0700);
                                char *dh_argv[] = {
                                    udhcpc_bin, "-n", "-q", "-t", "4", "-T", "1",
                                    "-i", "wlan0", "-s", UDHCPC_SCRIPT_PATH, NULL
                                };
                                (void)run_cmd_capture(dh_argv, NULL, 0, 5000ULL);
                                char env_ip[32], env_gw[20];
                                parse_net_env(env_ip, env_gw);
                                if (!env_ip[0]) {
                                    query_wlan0(&out_shm->wifi_state, &out_shm->wlan_ip_be32, out_shm->wlan_ip_str);
                                } else {
                                    snprintf(out_shm->wlan_ip_str, sizeof(out_shm->wlan_ip_str), "%.31s", env_ip);
                                    out_shm->wlan_ip_be32 = parse_ipv4_be32(env_ip);
                                    out_shm->wifi_state = (out_shm->wlan_ip_be32 != 0u) ? KSHM_WIFI_UP : KSHM_WIFI_NO_WLAN0;
                                }
                                snprintf(out_shm->gw_ip_str, sizeof(out_shm->gw_ip_str), "%.19s", env_gw);
                                if (out_shm->wlan_ip_be32 != 0u) {
                                    out_shm->net_mode_active = KSHM_NET_STA;
                                    st.state = KSHM_STATE_STA_JOINED;
                                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                                             "sta joined ip=%s gw=%s", out_shm->wlan_ip_str,
                                             out_shm->gw_ip_str[0] ? out_shm->gw_ip_str : "none");
                                } else {
                                    (void)stop_net_daemons(&nd, &sendd_pid, &sendd_pipe, &out_shm->zombies_reaped, false, false);
                                    st.state = KSHM_STATE_STA_MISS;
                                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "sta dhcp fail");
                                }
                            } else {
                                (void)stop_net_daemons(&nd, &sendd_pid, &sendd_pipe, &out_shm->zombies_reaped, false, false);
                                st.state = KSHM_STATE_STA_MISS;
                                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "sta fast miss");
                            }
                        }
                    }
                }
                }
            }
        } else if (c.cmd == KSHM_CMD_WIFI_AP_START) {
            if (!coh_passed) {
                st.err_code = KSHM_ERR_COH_REQUIRED;
                st.state = KSHM_STATE_ERROR;
            } else {
                if (coh_used_civac) el0_dc_civac(meta_shm, sizeof(*meta_shm));
                if (nd.borrow_only || (meta_shm->flags & KSHM_META_FLAG_BORROW_ONLY) ||
                    (c.flags & KSHM_META_FLAG_BORROW_ONLY)) {
                    nd.borrow_only = true;
                    st.err_code = KSHM_ERR_BAD_STATE;
                    st.state = KSHM_STATE_ERROR;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                             "reject AP_START in BORROW mode");
                } else {
                (void)stop_net_daemons(&nd, &sendd_pid, &sendd_pipe, &out_shm->zombies_reaped, false, false);
                (void)mkdir(KONESTRA_DIR, 0700);

                char prefix[24];
                memcpy(prefix, meta_shm->ap_prefix, 23);
                prefix[23] = '\0';
                if (!safe_ap_prefix(prefix, 16)) strcpy(prefix, "Z5II-");
                char sfx[5];
                get_wlan0_suffix4(sfx);
                snprintf(out_shm->ap_ssid, sizeof(out_shm->ap_ssid), "%s%s", prefix, sfx);
                if (!gen_random_psk(out_shm->ap_psk)) strcpy(out_shm->ap_psk, "7K4M9P2R");
                if (meta_shm->url_token[0]) {
                    snprintf(out_shm->url_token, sizeof(out_shm->url_token), "%.15s", meta_shm->url_token);
                } else if (!gen_random_hex_token(out_shm->url_token, 4)) {
                    strcpy(out_shm->url_token, "a1b2c3d4");
                }
                out_shm->ap_client_ip[0] = '\0';
                out_shm->ap_client_count = 0;

                bool portal = (meta_shm->flags & KSHM_META_FLAG_AP_PORTAL) != 0u ||
                              (meta_shm->net_flags & KSHM_META_FLAG_AP_PORTAL) != 0u;
                bool force_2g = (meta_shm->ap_band_pref == 2u) ||
                                ((meta_shm->flags & KSHM_META_FLAG_AP_FORCE_2G) != 0u);
                char hostapd_bin[256], udhcpd_bin[256];
                bool have_ap_bins = resolve_net_bin("hostapd", hostapd_bin) &&
                                    resolve_net_bin("udhcpd", udhcpd_bin);
                if (!have_ap_bins) {
                    st.err_code = KSHM_ERR_NO_WIFI;
                    st.state = KSHM_STATE_NO_WIFI;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "missing hostapd/udhcpd");
                } else {
                    bool started = false;
                    uint32_t band = 0, chn = 0;
                    if (!force_2g) {
                        if (start_hostapd_band(&nd, hostapd_bin, out_shm->ap_ssid, out_shm->ap_psk,
                                               true, &out_shm->zombies_reaped)) {
                            started = true;
                            band = 5u;
                            chn = 36u;
                        }
                    }
                    if (!started && meta_shm->ap_band_pref != 1u) {
                        if (start_hostapd_band(&nd, hostapd_bin, out_shm->ap_ssid, out_shm->ap_psk,
                                               false, &out_shm->zombies_reaped)) {
                            started = true;
                            band = 2u;
                            chn = 6u;
                        }
                    }
                    if (!started) {
                        (void)stop_net_daemons(&nd, &sendd_pid, &sendd_pipe, &out_shm->zombies_reaped, false, false);
                        st.err_code = KSHM_ERR_NO_WIFI;
                        st.state = KSHM_STATE_ERROR;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "hostapd start fail");
                    } else {
                        nd.managed_wlan0 = true;
                        nd.net_owned_by_kboot = true;
                        bool allow_lo_ap = (meta_shm->flags & KSHM_META_FLAG_ALLOW_LOOPBACK) != 0u;
                        int ex_ap = wlan0_exists_tri();
                        bool ip_ok = true;
                        if (ex_ap == 1 || (g_net_bin_dir && g_net_bin_dir[0])) {
                            int rc1 = run_ip_cmd("addr", "flush", "dev", "wlan0", NULL);
                            int rc2 = run_ip_cmd("addr", "add", "192.168.42.1/24", "dev", "wlan0");
                            int rc3 = run_ip_cmd("link", "set", "wlan0", "up", NULL);
                            if (rc1 != 0 || rc2 != 0 || rc3 != 0) ip_ok = false;
                        } else if (!allow_lo_ap) {
                            ip_ok = false;
                        }

                        char dconf[1024];
                        if (portal) {
                            snprintf(dconf, sizeof(dconf),
                                     "start 192.168.42.10\n"
                                     "end 192.168.42.50\n"
                                     "interface wlan0\n"
                                     "max_leases 4\n"
                                     "lease_file %s\n"
                                     "opt subnet 255.255.255.0\n"
                                     "opt router 192.168.42.1\n"
                                     "opt dns 192.168.42.1\n"
                                     "opt lease 300\n",
                                     UDHCPD_LEASES_PATH);
                        } else {
                            /* Default 2-stage QR mode: RFC 8910 Option 114 unrestricted suppresses iOS CNA! */
                            snprintf(dconf, sizeof(dconf),
                                     "start 192.168.42.10\n"
                                     "end 192.168.42.50\n"
                                     "interface wlan0\n"
                                     "max_leases 4\n"
                                     "lease_file %s\n"
                                     "opt subnet 255.255.255.0\n"
                                     "opt lease 300\n"
                                     "option 0x72 %s\n",
                                     UDHCPD_LEASES_PATH, CAPPORT_UNRESTRICTED_HEX);
                        }
                        bool conf_ok = write_text_file(UDHCPD_CONF_PATH, dconf, 0600) &&
                                       write_text_file(UDHCPD_LEASES_PATH, "", 0600);

                        pid_t dh = (ip_ok && conf_ok) ? fork() : -1;
                        if (dh == 0) {
                            int dn = open("/dev/null", O_RDWR);
                            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
                            execl(udhcpd_bin, udhcpd_bin, "-f", UDHCPD_CONF_PATH, (char *)NULL);
                            _exit(127);
                        }
                        if (dh > 0) nd.udhcpd_pid = dh;

                        /* R267 [H-1]: Verify hostapd alive + udhcpd alive + interface IPv4 verified! */
                        bool ap_ready_ok = ip_ok && conf_ok && (nd.hostapd_pid > 0) && (nd.udhcpd_pid > 0);
                        if (ap_ready_ok) {
                            usleep(50000);
                            int wst = 0;
                            if (waitpid(nd.hostapd_pid, &wst, WNOHANG) == nd.hostapd_pid) {
                                nd.hostapd_pid = -1;
                                out_shm->zombies_reaped++;
                                ap_ready_ok = false;
                            }
                            if (waitpid(nd.udhcpd_pid, &wst, WNOHANG) == nd.udhcpd_pid) {
                                nd.udhcpd_pid = -1;
                                out_shm->zombies_reaped++;
                                ap_ready_ok = false;
                            }
                        }
                        if (ap_ready_ok && !allow_lo_ap) {
                            query_wlan0(&out_shm->wifi_state, &out_shm->wlan_ip_be32, out_shm->wlan_ip_str);
                            if (out_shm->wifi_state != KSHM_WIFI_UP || out_shm->wlan_ip_be32 != 0xC0A82A01u) {
                                ap_ready_ok = false;
                            }
                        }
                        if (!ap_ready_ok) {
                            (void)stop_net_daemons(&nd, &sendd_pid, &sendd_pipe, &out_shm->zombies_reaped,
                                                   true, false);
                            st.err_code = KSHM_ERR_NO_WIFI;
                            st.state = KSHM_STATE_ERROR;
                            snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "ap readiness verify fail");
                        } else {
                            out_shm->ap_band_actual = band;
                            out_shm->ap_channel = chn;
                            if (allow_lo_ap && ex_ap != 1) {
                                strcpy(out_shm->wlan_ip_str, "127.0.0.1");
                                out_shm->wlan_ip_be32 = 0x7F000001u;
                                out_shm->wifi_state = KSHM_WIFI_LOOPBACK;
                            } else {
                                strcpy(out_shm->wlan_ip_str, "192.168.42.1");
                                out_shm->wlan_ip_be32 = 0xC0A82A01u;
                                out_shm->wifi_state = KSHM_WIFI_UP;
                            }
                            out_shm->net_mode_active = portal ? KSHM_NET_AP_PORTAL : KSHM_NET_AP;
                            st.state = KSHM_STATE_AP_READY;
                            snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                                     "ap %s %uGHz ch%u portal=%d", out_shm->ap_ssid, band, chn, portal ? 1 : 0);
                        }
                    }
                }
                }
            }
        } else if (c.cmd == KSHM_CMD_DISCOVER) {
            if (!coh_passed) {
                st.err_code = KSHM_ERR_COH_REQUIRED;
                st.state = KSHM_STATE_ERROR;
            } else {
                if (coh_used_civac) el0_dc_civac(meta_shm, sizeof(*meta_shm));
                char bind_ip[64], gw_ip[32], port_str[16], ttl_str[16], gw_port_str[16];
                memcpy(bind_ip, meta_shm->bind_ip, 63); bind_ip[63] = '\0';
                memcpy(gw_ip, meta_shm->gw_ip, 31);     gw_ip[31] = '\0';
                if (!bind_ip[0]) {
                    if (out_shm->wlan_ip_str[0]) snprintf(bind_ip, sizeof(bind_ip), "%s", out_shm->wlan_ip_str);
                    else strcpy(bind_ip, "127.0.0.1");
                }
                if (!gw_ip[0] && out_shm->gw_ip_str[0]) {
                    snprintf(gw_ip, sizeof(gw_ip), "%s", out_shm->gw_ip_str);
                }
                uint32_t dport = meta_shm->port ? meta_shm->port : KSHM_DEFAULT_PORT;
                uint32_t gport = (c.data_len > 0 && c.data_len <= 65535u) ? c.data_len : KSHM_DEFAULT_PORT;
                uint32_t dttl = (meta_shm->ttl >= 1u && meta_shm->ttl <= 10u) ? meta_shm->ttl : 2u;
                snprintf(port_str, sizeof(port_str), "%u", dport);
                snprintf(gw_port_str, sizeof(gw_port_str), "%u", gport);
                snprintf(ttl_str, sizeof(ttl_str), "%u", dttl);

                char *d_argv[16];
                int n = 0;
                d_argv[n++] = (char *)sendd_exe;
                d_argv[n++] = "discover";
                d_argv[n++] = "--http-lan";
                d_argv[n++] = "--bind";
                d_argv[n++] = bind_ip;
                d_argv[n++] = "--port";
                d_argv[n++] = port_str;
                d_argv[n++] = "--ttl";
                d_argv[n++] = ttl_str;
                if (gw_ip[0]) {
                    d_argv[n++] = "--gateway";
                    d_argv[n++] = gw_ip;
                    d_argv[n++] = "--gw-port";
                    d_argv[n++] = gw_port_str;
                }
                d_argv[n] = NULL;

                char dbuf[4096];
                (void)run_cmd_capture(d_argv, dbuf, sizeof(dbuf), (uint64_t)(dttl + 2u) * 1000ULL);
                parse_discover_output(dbuf, out_shm, discovered_certs);
                st.state = KSHM_STATE_IDLE;
                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                         "discover peers=%u gw=%s", out_shm->peer_count, gw_ip[0] ? gw_ip : "none");
            }
        } else if (c.cmd == KSHM_CMD_POLL_STATUS) {
            out_shm->ap_client_count = poll_ap_dhcp_leases(out_shm->ap_client_ip);
            snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                     "poll clients=%u ip=%s", out_shm->ap_client_count,
                     out_shm->ap_client_ip[0] ? out_shm->ap_client_ip : "none");
        } else if (c.cmd == KSHM_CMD_NET_DOWN) {
            if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
            if (nd.borrow_only) {
                /* R266 C-2: NEVER touch stock wlan0 in BORROW mode! Stop sendd only & return error. */
                kill_and_reap_ms(&sendd_pid, &sendd_pipe, &out_shm->zombies_reaped, 250ULL);
                st.sendd_pid = 0;
                st.err_code = KSHM_ERR_BAD_STATE;
                st.state = KSHM_STATE_ERROR;
                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                         "reject NET_DOWN in BORROW mode");
            } else {
                bool owner_down = (c.flags & KSHM_NET_DOWN_FLAG_OWNER) != 0u;
                bool down_ok = stop_net_daemons(&nd, &sendd_pid, &sendd_pipe,
                                                &out_shm->zombies_reaped, true, owner_down);
                st.sendd_pid = 0;
                out_shm->ap_client_ip[0] = '\0';
                out_shm->ap_client_count = 0;
                out_shm->net_mode_active = KSHM_NET_NONE;
                out_shm->ap_band_actual = 0;
                out_shm->ap_channel = 0;
                if (down_ok) {
                    out_shm->wifi_state = KSHM_WIFI_NO_WLAN0;
                    out_shm->wlan_ip_be32 = 0;
                    out_shm->wlan_ip_str[0] = '\0';
                    st.state = KSHM_STATE_NET_DOWN;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "net down clean");
                } else {
                    /* R266 C-3: Return genuine error when daemons/wlan0 failed to tear down! */
                    st.err_code = KSHM_ERR_IO;
                    st.state = KSHM_STATE_ERROR;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "net down failed");
                }
            }
        } else if (c.cmd == KSHM_CMD_STAGE_BEGIN) {
            if (!coh_passed) {
                st.err_code = KSHM_ERR_COH_REQUIRED;
                st.state = KSHM_STATE_ERROR;
                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "coh gate required");
            } else {
                if (coh_used_civac) el0_dc_civac(meta_shm, sizeof(*meta_shm));
                if (meta_shm->flags & KSHM_META_FLAG_BORROW_ONLY) nd.borrow_only = true;
                if ((meta_shm->flags & KSHM_META_FLAG_FORCE_CIVAC) && g_el0_cache_ok) {
                    coh_used_civac = true;
                    el0_dc_civac(meta_shm, sizeof(*meta_shm));
                }
                if (stage_fd >= 0) { close(stage_fd); stage_fd = -1; }
                (void)mkdir(KONESTRA_DIR, 0700);
                char sname[65];
                memcpy(sname, meta_shm->stage_name, 64);
                sname[64] = '\0';
                if (!safe_stage_name(sname)) {
                    st.err_code = KSHM_ERR_BAD_HDR;
                    st.state = KSHM_STATE_ERROR;
                } else {
                    snprintf(stage_path, sizeof(stage_path), "%s/%s", KONESTRA_DIR, sname);
                    stage_fd = open(stage_path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0700);
                    if (stage_fd < 0) {
                        st.err_code = KSHM_ERR_IO;
                        st.state = KSHM_STATE_ERROR;
                    } else {
                        memcpy(stage_expect_sha, meta_shm->stage_sha256, 64);
                        stage_expect_sha[64] = '\0';
                        stage_expect_size = meta_shm->stage_total_size;
                        stage_written = 0;
                        kshm_sha256_init(&stage_sha);
                        st.bytes_rx = 0;
                        st.state = KSHM_STATE_STAGING;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "staging %s", sname);
                    }
                }
            }
        } else if (c.cmd == KSHM_CMD_STAGE_CHUNK) {
            if (st.state != KSHM_STATE_STAGING || stage_fd < 0) {
                st.err_code = KSHM_ERR_BAD_STATE;
                st.state = KSHM_STATE_ERROR;
            } else {
                const uint8_t *src = ring_shm + c.data_off;
                if (coh_used_civac) el0_dc_civac(src, c.data_len);
                uint32_t crc = kshm_crc32(src, c.data_len);
                if (crc != c.chunk_crc32) {
                    st.err_code = KSHM_ERR_BAD_CRC;
                    st.state = KSHM_STATE_ERROR;
                } else {
                    size_t off = 0;
                    bool ok = true;
                    while (off < c.data_len) {
                        ssize_t w = write(stage_fd, src + off, c.data_len - off);
                        if (w < 0 && errno == EINTR) continue;
                        if (w <= 0) { ok = false; break; }
                        off += (size_t)w;
                    }
                    if (!ok) {
                        st.err_code = KSHM_ERR_IO;
                        st.state = KSHM_STATE_ERROR;
                    } else {
                        kshm_sha256_update(&stage_sha, src, c.data_len);
                        stage_written += c.data_len;
                        st.bytes_rx = stage_written;
                    }
                }
            }
        } else if (c.cmd == KSHM_CMD_STAGE_FINISH) {
            if (st.state != KSHM_STATE_STAGING || stage_fd < 0) {
                st.err_code = KSHM_ERR_BAD_STATE;
                st.state = KSHM_STATE_ERROR;
            } else {
                char actual[65];
                kshm_sha256_final_hex(&stage_sha, actual);
                (void)fchmod(stage_fd, 0700);
                close(stage_fd);
                stage_fd = -1;
                memcpy(out_shm->staged_sha256, actual, 65);
                if (stage_written != stage_expect_size ||
                    (stage_expect_sha[0] && strcmp(actual, stage_expect_sha) != 0)) {
                    (void)unlink(stage_path);
                    st.err_code = KSHM_ERR_BAD_HASH;
                    st.state = KSHM_STATE_ERROR;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "stage hash mismatch");
                } else {
                    st.state = KSHM_STATE_IDLE;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "staged ok %llu B",
                             (unsigned long long)stage_written);
                }
            }
        } else if (c.cmd == KSHM_CMD_SESS_START) {
            if (!coh_passed) {
                st.err_code = KSHM_ERR_COH_REQUIRED;
                st.state = KSHM_STATE_ERROR;
                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "coh gate required");
            } else {
                if (coh_used_civac) el0_dc_civac(meta_shm, sizeof(*meta_shm));
                if (meta_shm->flags & KSHM_META_FLAG_BORROW_ONLY) nd.borrow_only = true;
                if ((meta_shm->flags & KSHM_META_FLAG_FORCE_CIVAC) && g_el0_cache_ok) {
                    coh_used_civac = true;
                    el0_dc_civac(meta_shm, sizeof(*meta_shm));
                }
                if (sendd_pid > 0) kill_and_reap(&sendd_pid, &sendd_pipe, &out_shm->zombies_reaped);
                if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
                char fname[128], bind_ip[64], peer_ip[64], cert[80], tok[16];
                char size_str[32], ttl_str[16], idle_str[16], port_str[16];
                memcpy(fname, meta_shm->filename, sizeof(fname) - 1); fname[sizeof(fname) - 1] = '\0';
                memcpy(bind_ip, meta_shm->bind_ip, sizeof(bind_ip) - 1); bind_ip[sizeof(bind_ip) - 1] = '\0';
                memcpy(peer_ip, meta_shm->peer_ip, sizeof(peer_ip) - 1); peer_ip[sizeof(peer_ip) - 1] = '\0';
                memcpy(cert, meta_shm->cert_sha256, sizeof(cert) - 1); cert[sizeof(cert) - 1] = '\0';
                memcpy(tok, meta_shm->url_token, sizeof(tok) - 1); tok[sizeof(tok) - 1] = '\0';
                if (!tok[0] && out_shm->url_token[0] && (meta_shm->flags & KSHM_META_FLAG_TOKEN_AUTH)) {
                    snprintf(tok, sizeof(tok), "%.15s", out_shm->url_token);
                }
                uint32_t port_num = meta_shm->port ? meta_shm->port : KSHM_DEFAULT_PORT;

                bool bind_ok = true;
                if (!bind_ip[0]) {
                    query_wlan0(&out_shm->wifi_state, &out_shm->wlan_ip_be32, out_shm->wlan_ip_str);
                    if (out_shm->wifi_state == KSHM_WIFI_UP) {
                        snprintf(bind_ip, sizeof(bind_ip), "%s", out_shm->wlan_ip_str);
                    } else if (meta_shm->flags & KSHM_META_FLAG_ALLOW_LOOPBACK) {
                        strcpy(bind_ip, "127.0.0.1");
                        out_shm->wifi_state = KSHM_WIFI_LOOPBACK;
                        out_shm->wlan_ip_be32 = 0x7F000001u;
                        strcpy(out_shm->wlan_ip_str, "127.0.0.1");
                    } else {
                        bind_ok = false;
                        st.err_code = KSHM_ERR_NO_WIFI;
                        st.state = KSHM_STATE_NO_WIFI;
                        out_shm->serve_port = 0;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "wlan0 down");
                    }
                } else {
                    out_shm->wlan_ip_be32 = parse_ipv4_be32(bind_ip);
                    snprintf(out_shm->wlan_ip_str, sizeof(out_shm->wlan_ip_str), "%.31s", bind_ip);
                    out_shm->wifi_state = (!strcmp(bind_ip, "127.0.0.1")) ? KSHM_WIFI_LOOPBACK : KSHM_WIFI_UP;
                }

                if (bind_ok) {
                    if (!peer_ip[0]) strcpy(peer_ip, "127.0.0.1");
                    bool peer_requires_tls = (meta_shm->flags & KSHM_META_FLAG_HTTPS_PEER) != 0u;
                    if (c.mode == KSHM_MODE_LOCALSEND_TLS && !cert[0]) {
                        uint32_t pip_be = parse_ipv4_be32(peer_ip);
                        for (uint32_t pi = 0; pi < out_shm->peer_count && pi < KSHM_MAX_PEERS; pi++) {
                            if (out_shm->peers[pi].ip_be32 == pip_be &&
                                out_shm->peers[pi].port == (uint16_t)port_num &&
                                out_shm->peers[pi].is_https) {
                                peer_requires_tls = true;
                                if (discovered_certs[pi][0]) {
                                    snprintf(cert, sizeof(cert), "%.64s", discovered_certs[pi]);
                                }
                                break;
                            }
                        }
                    }
                    /* R246 M-1: NEVER silently downgrade an HTTPS LocalSend peer to plaintext HTTP! */
                    if (c.mode == KSHM_MODE_LOCALSEND_TLS && peer_requires_tls && !cert[0]) {
                        st.err_code = KSHM_ERR_BAD_HDR;
                        st.state = KSHM_STATE_ERROR;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                                 "https peer missing 64-hex cert (fail-closed)");
                        bind_ok = false;
                    }
                }
                if (bind_ok) {
                    uint32_t ttl_v = (meta_shm->ttl >= 1u && meta_shm->ttl <= 600u) ? meta_shm->ttl : 300u;
                    uint32_t idle_v = (meta_shm->idle >= 1u && meta_shm->idle <= 60u) ? meta_shm->idle : 60u;
                    /* R257 L-2: Read full 32-bit monotonic p2f_seq from ctrl.p2f_seq (fallback meta->p2f_seq) */
                    uint32_t p2f_seq_v = c.p2f_seq ? c.p2f_seq : (uint32_t)meta_shm->p2f_seq;
                    uint32_t p2f_q_v = meta_shm->p2f_queued;
                    uint32_t p2f_s_v = meta_shm->p2f_sent;
                    char p2f_seq_str[16], p2f_q_str[16], p2f_s_str[16];
                    sess_ttl_ms = (uint64_t)ttl_v * 1000ULL;
                    snprintf(size_str, sizeof(size_str), "%llu", (unsigned long long)c.file_size);
                    snprintf(ttl_str, sizeof(ttl_str), "%u", ttl_v);
                    snprintf(idle_str, sizeof(idle_str), "%u", idle_v);
                    snprintf(port_str, sizeof(port_str), "%u", port_num);
                    snprintf(p2f_seq_str, sizeof(p2f_seq_str), "%u", p2f_seq_v);
                    snprintf(p2f_q_str, sizeof(p2f_q_str), "%u", p2f_q_v);
                    snprintf(p2f_s_str, sizeof(p2f_s_str), "%u", p2f_s_v);

                    int in_p[2] = { -1, -1 }, out_p[2] = { -1, -1 }, rep_sp[2] = { -1, -1 };
                    bool want_replay = ((c.mode == KSHM_MODE_WEBDROP || c.mode == KSHM_MODE_WEBDROP_PORTAL) && tok[0] != '\0');
                    if (pipe2(in_p, O_CLOEXEC) != 0 || pipe2(out_p, O_CLOEXEC) != 0 ||
                        (want_replay && socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, rep_sp) != 0)) {
                        if (in_p[0] >= 0) { close(in_p[0]); close(in_p[1]); }
                        if (out_p[0] >= 0) { close(out_p[0]); close(out_p[1]); }
                        if (rep_sp[0] >= 0) { close(rep_sp[0]); close(rep_sp[1]); }
                        st.err_code = KSHM_ERR_SPAWN;
                        st.state = KSHM_STATE_ERROR;
                    } else {
                        pid_t ch = fork();
                        if (ch < 0) {
                            close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]);
                            if (rep_sp[0] >= 0) { close(rep_sp[0]); close(rep_sp[1]); }
                            st.err_code = KSHM_ERR_SPAWN;
                            st.state = KSHM_STATE_ERROR;
                        } else if (ch == 0) {
                            dup2(in_p[0], 0);
                            dup2(out_p[1], 1);
                            int dn = open("/dev/null", O_WRONLY);
                            if (dn >= 0) { dup2(dn, 2); if (dn > 2) close(dn); }
                            char rep_fd_str[16] = {0};
                            if (rep_sp[1] >= 0) {
                                /* Inherit replay socket across execv on fd 3! */
                                dup2(rep_sp[1], 3);
                                int fl3 = fcntl(3, F_GETFD, 0);
                                if (fl3 >= 0) (void)fcntl(3, F_SETFD, fl3 & ~FD_CLOEXEC);
                                strcpy(rep_fd_str, "3");
                            }
                            char *s_argv[40];
                            int sn = 0;
                            s_argv[sn++] = (char *)sendd_exe;
                            if (c.mode == KSHM_MODE_WEBDROP || c.mode == KSHM_MODE_WEBDROP_PORTAL) {
                                s_argv[sn++] = "web";
                                s_argv[sn++] = "--qr";
                                s_argv[sn++] = "--pin";
                                s_argv[sn++] = "--http-lan";
                                if (tok[0]) { s_argv[sn++] = "--token"; s_argv[sn++] = tok; }
                                if (p2f_seq_v > 0u || (meta_shm->flags & KSHM_META_FLAG_P2F_FEED)) {
                                    s_argv[sn++] = "--p2f-seq"; s_argv[sn++] = p2f_seq_str;
                                    s_argv[sn++] = "--p2f-queued"; s_argv[sn++] = p2f_q_str;
                                    s_argv[sn++] = "--p2f-sent"; s_argv[sn++] = p2f_s_str;
                                }
                                if (rep_fd_str[0]) {
                                    s_argv[sn++] = "--replay-sock"; s_argv[sn++] = rep_fd_str;
                                    const char *gm = getenv("KONESTRA_GRACE_MS");
                                    if (gm && gm[0]) { s_argv[sn++] = "--grace-ms"; s_argv[sn++] = (char *)gm; }
                                }
                                if (c.mode == KSHM_MODE_WEBDROP_PORTAL) {
                                    s_argv[sn++] = "--portal";
                                    const char *pp = getenv("KONESTRA_PORTAL_PORT");
                                    const char *dp = getenv("KONESTRA_DNS_PORT");
                                    if (pp && pp[0]) { s_argv[sn++] = "--portal-port"; s_argv[sn++] = (char *)pp; }
                                    if (dp && dp[0]) { s_argv[sn++] = "--dns-port"; s_argv[sn++] = (char *)dp; }
                                }
                                s_argv[sn++] = "--bind"; s_argv[sn++] = bind_ip;
                                s_argv[sn++] = "--port"; s_argv[sn++] = port_str;
                                s_argv[sn++] = "--pipe"; s_argv[sn++] = fname;
                                s_argv[sn++] = "--size"; s_argv[sn++] = size_str;
                                s_argv[sn++] = "--ttl";  s_argv[sn++] = ttl_str;
                                s_argv[sn++] = "--idle"; s_argv[sn++] = idle_str;
                            } else {
                                s_argv[sn++] = "push";
                                s_argv[sn++] = "--bind";   s_argv[sn++] = bind_ip;
                                s_argv[sn++] = "--peer";   s_argv[sn++] = peer_ip;
                                s_argv[sn++] = "--remote"; s_argv[sn++] = port_str;
                                s_argv[sn++] = "--pipe";   s_argv[sn++] = fname;
                                s_argv[sn++] = "--size";   s_argv[sn++] = size_str;
                                s_argv[sn++] = "--ttl";    s_argv[sn++] = ttl_str;
                                s_argv[sn++] = "--idle";   s_argv[sn++] = idle_str;
                                if (cert[0]) {
                                    s_argv[sn++] = "--cert-sha256";
                                    s_argv[sn++] = cert;
                                } else {
                                    s_argv[sn++] = "--http-lan";
                                }
                            }
                            s_argv[sn] = NULL;
                            execv(s_argv[0], s_argv);
                            _exit(127);
                        } else {
                            close(in_p[0]);
                            close(out_p[1]);
                            if (rep_sp[1] >= 0) close(rep_sp[1]);
                            replay_parent = rep_sp[0];
                            out_shm->downloads_ok = 0;
                            int fl = fcntl(in_p[1], F_GETFL, 0);
                            if (fl >= 0) (void)fcntl(in_p[1], F_SETFL, fl | O_NONBLOCK);
                            sendd_pid = ch;
                            sendd_pipe = in_p[1];
                            sess_expect_size = c.file_size;
                            sess_sent = 0;
                            last_sess = c.session_id;
                            st.session_id = c.session_id;
                            st.sendd_pid = (uint32_t)ch;
                            st.bytes_rx = 0;
                            st.bytes_tx = 0;
                            st.vm_rss_kb = 0;
                            st.vm_hwm_kb = 0;
                            out_shm->sendd_samples = 0;
                            out_shm->sendd_write_bytes = 0;
                            out_shm->last_sendd_status = 0;
                            out_shm->last_pipe_errno = 0;
                            out_shm->pin[0] = '\0';
                            out_shm->url[0] = '\0';
                            out_shm->qr_len = 0;
                            out_shm->serve_port = port_num;
                            if (tok[0]) snprintf(out_shm->url_token, sizeof(out_shm->url_token), "%.15s", tok);

                            enum banner_result br = BANNER_OK;
                            if (c.mode == KSHM_MODE_WEBDROP || c.mode == KSHM_MODE_WEBDROP_PORTAL) {
                                br = parse_webdrop_banner(out_p[0], out_shm,
                                                          ctrl_shm, stat_shm, c.seq, coh_used_civac,
                                                          &last_rtos_hb_val, &last_rtos_hb_ms,
                                                          &last_hb, watchdog_ms);
                            }
                            close(out_p[0]);
                            if (br == BANNER_WATCHDOG) {
                                cleanup_and_exit(base, mfd, lock_fd, lock_path, true,
                                                 &stage_fd, &sendd_pid, &sendd_pipe, &nd,
                                                 stat_shm, out_shm, &st, last_ack, KSHM_ERR_WATCHDOG,
                                                 "kboot watchdog timeout in banner");
                                return 0;
                            }
                            if (br == BANNER_INTERRUPTED) {
                                kill_and_reap(&sendd_pid, &sendd_pipe, &out_shm->zombies_reaped);
                                st.sendd_pid = 0;
                                out_shm->serve_port = 0;
                                continue;
                            }
                            if (br != BANNER_OK) {
                                kill_and_reap(&sendd_pid, &sendd_pipe, &out_shm->zombies_reaped);
                                st.sendd_pid = 0;
                                out_shm->serve_port = 0;
                                st.err_code = KSHM_ERR_SPAWN;
                                st.state = KSHM_STATE_ERROR;
                                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg), "webdrop banner fail");
                            } else {
                                st.state = KSHM_STATE_RUNNING;
                                sample_mem(sendd_pid, &st, out_shm);
                                snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                                         "serving %s:%u pin=%s", bind_ip, port_num, out_shm->pin);
                            }
                        }
                    }
                }
            }
        } else if (c.cmd == KSHM_CMD_DATA_CHUNK) {
            if ((st.state != KSHM_STATE_RUNNING && st.state != KSHM_STATE_REWIND) ||
                sendd_pipe < 0 || c.session_id != last_sess) {
                st.err_code = KSHM_ERR_BAD_STATE;
                st.state = KSHM_STATE_ERROR;
            } else {
                st.state = KSHM_STATE_RUNNING;
                const uint8_t *src = ring_shm + c.data_off;
                if (coh_used_civac) el0_dc_civac(src, c.data_len);
                uint32_t crc = kshm_crc32(src, c.data_len);
                if (crc != c.chunk_crc32) {
                    st.err_code = KSHM_ERR_BAD_CRC;
                    st.state = KSHM_STATE_ERROR;
                } else {
                    size_t off = 0;
                    bool interrupted = false, wd_exp = false, io_err = false;
                    uint32_t p_errno = 0;
                    while (off < c.data_len) {
                        if (poll_ctrl_interrupt(ctrl_shm, stat_shm, c.seq, coh_used_civac,
                                                &last_rtos_hb_val, &last_rtos_hb_ms, &last_hb,
                                                watchdog_ms, &wd_exp)) {
                            interrupted = true;
                            break;
                        }
                        /* Also refresh AP DHCP lease status while waiting for client to start download! */
                        if (out_shm->net_mode_active == KSHM_NET_AP ||
                            out_shm->net_mode_active == KSHM_NET_AP_PORTAL) {
                            if (out_shm->ap_client_count == 0u) {
                                out_shm->ap_client_count = poll_ap_dhcp_leases(out_shm->ap_client_ip);
                                if (out_shm->ap_client_count > 0u) {
                                    el0_dc_cvac(out_shm, sizeof(*out_shm));
                                }
                            }
                        }
                        struct pollfd pfd = { .fd = sendd_pipe, .events = POLLOUT };
                        int pr = poll(&pfd, 1, 20);
                        if (pr < 0) {
                            if (errno == EINTR) continue;
                            p_errno = (uint32_t)errno;
                            io_err = true;
                            break;
                        }
                        if (pr == 0) continue;
                        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                            p_errno = EPIPE;
                            io_err = true;
                            break;
                        }
                        ssize_t w = write(sendd_pipe, src + off, c.data_len - off);
                        if (w < 0) {
                            if (errno == EAGAIN || errno == EINTR) continue;
                            p_errno = (uint32_t)errno;
                            io_err = true;
                            break;
                        }
                        off += (size_t)w;
                    }
                    if (wd_exp) {
                        cleanup_and_exit(base, mfd, lock_fd, lock_path, true,
                                         &stage_fd, &sendd_pid, &sendd_pipe, &nd,
                                         stat_shm, out_shm, &st, last_ack, KSHM_ERR_WATCHDOG,
                                         "kboot watchdog timeout in chunk");
                        return 0;
                    }
                    if (interrupted) continue;
                    if (io_err) {
                        out_shm->last_pipe_errno = p_errno;
                        out_shm->last_sendd_status = kill_and_reap(&sendd_pid, &sendd_pipe, &out_shm->zombies_reaped);
                        st.sendd_pid = 0;
                        st.err_code = KSHM_ERR_IO;
                        st.state = KSHM_STATE_ERROR;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                                 "pipe write err=%u sendd_st=0x%02x",
                                 out_shm->last_pipe_errno, out_shm->last_sendd_status);
                    } else {
                        sess_sent += c.data_len;
                        st.bytes_rx = sess_sent;
                        st.bytes_tx = sess_sent;
                        if ((sess_sent & 0x3FFFFu) == 0 || sess_sent == sess_expect_size)
                            sample_mem(sendd_pid, &st, out_shm);
                    }
                }
            }
        } else if (c.cmd == KSHM_CMD_DATA_EOF) {
            if (st.state != KSHM_STATE_RUNNING || sendd_pid <= 0 || c.session_id != last_sess) {
                st.err_code = KSHM_ERR_BAD_STATE;
                st.state = KSHM_STATE_ERROR;
            } else {
                if (sendd_pipe >= 0) { close(sendd_pipe); sendd_pipe = -1; }
                int wst = 0;
                pid_t r = 0;
                /* R248 M-1: Align DATA_EOF wait ceiling to sess_ttl_ms + 15s (never kill sendd early!) */
                uint64_t end = mono_ms() + sess_ttl_ms + 15000ULL;
                bool interrupted = false, wd_exp = false, rewind_req = false;
                while (mono_ms() < end) {
                    if (poll_ctrl_interrupt(ctrl_shm, stat_shm, c.seq, coh_used_civac,
                                            &last_rtos_hb_val, &last_rtos_hb_ms, &last_hb,
                                            watchdog_ms, &wd_exp)) {
                        interrupted = true;
                        break;
                    }
                    if (replay_parent >= 0) {
                        struct pollfd rpf = { .fd = replay_parent, .events = POLLIN };
                        if (poll(&rpf, 1, 0) > 0 && (rpf.revents & POLLIN)) {
                            char rcmd = 0;
                            if (read(replay_parent, &rcmd, 1) == 1) {
                                if (rcmd == 'D') {
                                    out_shm->downloads_ok++;
                                    el0_dc_cvac(out_shm, sizeof(*out_shm));
                                } else if (rcmd == 'R') {
                                    int np[2] = { -1, -1 };
                                    if (pipe2(np, O_CLOEXEC) == 0 && send_replay_pipe_fd(replay_parent, np[0])) {
                                        close(np[0]);
                                        int fl = fcntl(np[1], F_GETFL, 0);
                                        if (fl >= 0) (void)fcntl(np[1], F_SETFL, fl | O_NONBLOCK);
                                        sendd_pipe = np[1];
                                        sess_sent = 0;
                                        rewind_req = true;
                                        break;
                                    }
                                    if (np[0] >= 0) { close(np[0]); close(np[1]); }
                                }
                            }
                        }
                    }
                    sample_mem(sendd_pid, &st, out_shm);
                    r = waitpid(sendd_pid, &wst, WNOHANG);
                    if (r == sendd_pid) break;
                    usleep(10000);
                }
                if (wd_exp) {
                    if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
                    cleanup_and_exit(base, mfd, lock_fd, lock_path, true,
                                     &stage_fd, &sendd_pid, &sendd_pipe, &nd,
                                     stat_shm, out_shm, &st, last_ack, KSHM_ERR_WATCHDOG,
                                     "kboot watchdog timeout in eof");
                    return 0;
                }
                if (interrupted) continue;
                if (rewind_req) {
                    st.state = KSHM_STATE_REWIND;
                    snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                             "sess %u rewind dl=%u", c.session_id, out_shm->downloads_ok);
                } else if (r == sendd_pid) {
                    if (replay_parent >= 0) {
                        struct pollfd rpf = { .fd = replay_parent, .events = POLLIN };
                        char rcmd = 0;
                        while (poll(&rpf, 1, 0) > 0 && (rpf.revents & POLLIN) && read(replay_parent, &rcmd, 1) == 1) {
                            if (rcmd == 'D') out_shm->downloads_ok++;
                        }
                        close(replay_parent);
                        replay_parent = -1;
                    }
                    sendd_pid = -1;
                    out_shm->zombies_reaped++;
                    st.sendd_pid = 0;
                    out_shm->tmp_files_left = count_leaked_tmp_files();
                    if (WIFEXITED(wst) && WEXITSTATUS(wst) == 0 && sess_sent == sess_expect_size) {
                        out_shm->sessions_ok++;
                        st.state = KSHM_STATE_IDLE;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                                 "sess %u ok bytes=%llu dl=%u", c.session_id,
                                 (unsigned long long)sess_sent, out_shm->downloads_ok);
                    } else {
                        out_shm->last_sendd_status = encode_wait_status(wst);
                        st.err_code = KSHM_ERR_IO;
                        st.state = KSHM_STATE_ERROR;
                        snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                                 "sendd exit status=0x%x sent=%llu", wst, (unsigned long long)sess_sent);
                    }
                } else {
                    if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
                    out_shm->last_pipe_errno = ETIMEDOUT;
                    out_shm->last_sendd_status = kill_and_reap(&sendd_pid, &sendd_pipe, &out_shm->zombies_reaped);
                    st.sendd_pid = 0;
                    st.err_code = KSHM_ERR_IO;
                    st.state = KSHM_STATE_ERROR;
                }
            }
        } else if (c.cmd == KSHM_CMD_SESS_ABORT) {
            if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
            kill_and_reap(&sendd_pid, &sendd_pipe, &out_shm->zombies_reaped);
            st.sendd_pid = 0;
            out_shm->tmp_files_left = count_leaked_tmp_files();
            sample_mem(-1, &st, out_shm);
            st.err_code = KSHM_ERR_ABORTED;
            st.state = KSHM_STATE_ABORTED;
            snprintf(out_shm->status_msg, sizeof(out_shm->status_msg),
                     "sess %u aborted at %llu B", c.session_id, (unsigned long long)sess_sent);
        } else if (c.cmd == KSHM_CMD_DAEMON_EXIT) {
            if (replay_parent >= 0) { close(replay_parent); replay_parent = -1; }
            cleanup_and_exit(base, mfd, lock_fd, lock_path, true,
                             &stage_fd, &sendd_pid, &sendd_pipe, &nd,
                             stat_shm, out_shm, &st, c.seq, KSHM_OK, "kboot clean exit");
            return 0;
        }

        st.ack_seq = c.seq;
        last_ack = c.seq;
        publish_stat(stat_shm, out_shm, &st);
    }
}
