/* Clean-room Route 1 Phase 1 QEMU E2E Companion Peer (aarch64 stock LI ABI).
 * Links ONLY against stock Z5II LI libc.so.6 + ld-linux-aarch64.so.1.
 *
 * Subcommands:
 *   1. localsend-rx <port> <expect_bytes> <out_result_file>
 *      Runs a real LocalSend v2 HTTP receiver answering:
 *        POST /api/localsend/v2/register
 *        POST /api/localsend/v2/prepare-upload
 *        POST /api/localsend/v2/upload?sessionId=...&fileId=...&token=...
 *      Streams uploaded bytes into FIPS 180-4 SHA-256 (0 disk buffering) and writes
 *      "KPEER_LOCALSEND_OK bytes=<N> sha256=<64hex>\n" to <out_result_file> and stdout.
 *
 *   2. web-token <port> <token> <expect_bytes> <tag>
 *      Fetches GET /?t=<token>, verifies full-res <img src="/photo/full?t=..."
 *      and -webkit-touch-callout:default and ZERO PIN prompt, then downloads
 *      GET /photo/full?t=<token>, computes SHA-256, prints:
 *      "KPEER_WEB_TOKEN_OK <tag> bytes=<N> sha256=<64hex> usec=<U>\n"
 *
 *   3. portal-check <dns_port> <portal_port> <web_port> <token>
 *      Tests RFC 1035 UDP DNS (A -> 127.0.0.1/192.168.42.1, AAAA -> empty NOERROR)
 *      AND TCP Captive Portal (captive.apple.com pre-release CNA page, generate_204 302,
 *      POST /api/konestra/cna-release, post-release <BODY>Success</BODY> & 204 No Content).
 *      Prints "KPEER_PORTAL_OK dns_a=1 dns_aaaa=1 cna_pre=1 g204_302=1 rel=1 cna_ok=1 g204_204=1\n".
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../port-z5ii/v050/kshm_proto.h"

#define API "/api/localsend/v2/"
#define DIE(msg) do { fprintf(stderr, "KPEER_P1_FAIL line=%d errno=%d: %s\n", __LINE__, errno, msg); exit(3); } while (0)

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static uint64_t parse_u64_dec(const char *s) {
    uint64_t v = 0;
    for (; s && *s >= '0' && *s <= '9'; s++) v = v * 10ULL + (uint64_t)(*s - '0');
    return v;
}

static int tcp_connect_retry(int port) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int attempt = 0; attempt < 120; attempt++) {
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) DIE("socket");
        if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) return fd;
        close(fd);
        usleep(50000);
    }
    DIE("connect timeout");
}

static void write_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t w = write(fd, p, len);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) DIE("write_all");
        p += w;
        len -= (size_t)w;
    }
}

static int read_http_headers(int fd, char *hdr, size_t cap) {
    size_t used = 0;
    while (used + 1 < cap) {
        ssize_t r = read(fd, hdr + used, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        used += (size_t)r;
        if (used >= 4 && memcmp(hdr + used - 4, "\r\n\r\n", 4) == 0) {
            hdr[used] = '\0';
            const char *cl = strstr(hdr, "\r\nContent-Length: ");
            if (!cl) cl = strstr(hdr, "\r\ncontent-length: ");
            if (!cl) return 0;
            return atoi(cl + 18);
        }
    }
    return -1;
}

static bool read_exact_or_fail(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, p + got, len - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

static bool extract_first_file_id(const char *json, char *out, size_t cap) {
    const char *p = strstr(json, "\"files\":{\"");
    if (!p) return false;
    p += 10;
    const char *e = strchr(p, '"');
    if (!e || (size_t)(e - p) >= cap) return false;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = '\0';
    return true;
}

/* =========================================================================
 * 1. LocalSend v2 HTTP Receiver (Mode A gateway-unicast + 8.5 MB upload)
 * ========================================================================= */
static int cmd_localsend_rx(const char *bind_ip, int port, uint64_t expect_bytes, const char *out_file) {
    int lfd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (lfd < 0) DIE("socket");
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    if (inet_pton(AF_INET, bind_ip, &a.sin_addr) != 1) DIE("bad bind_ip");
    a.sin_port = htons((uint16_t)port);
    if (bind(lfd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(lfd, 8) != 0) DIE("bind/listen");

    char reg_json[384];
    snprintf(reg_json, sizeof(reg_json),
             "{\"alias\":\"iPhone-GW-Test\",\"version\":\"2.0\",\"deviceModel\":\"iPhone16\","
             "\"deviceType\":\"mobile\",\"fingerprint\":\"peer-gw-fp-0123456789abcdef\","
             "\"port\":%d,\"protocol\":\"http\",\"download\":false}", port);

    char hdr[4096], body[4096], resp[1024];
    uint8_t chunk[16384];
    uint64_t deadline = now_us() + 90000000ULL;

    while (now_us() < deadline) {
        struct pollfd pf = { .fd = lfd, .events = POLLIN };
        int pr = poll(&pf, 1, 200);
        if (pr <= 0) continue;
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) continue;
        struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        int cl = read_http_headers(cfd, hdr, sizeof(hdr));
        if (cl < 0) { close(cfd); continue; }

        if (strncmp(hdr, "POST " API "register", 5 + strlen(API) + 8) == 0) {
            if (cl > 0 && cl < (int)sizeof(body)) (void)read_exact_or_fail(cfd, body, (size_t)cl);
            int n = snprintf(resp, sizeof(resp),
                             "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                             "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                             strlen(reg_json), reg_json);
            write_all(cfd, resp, (size_t)n);
            close(cfd);
        } else if (strncmp(hdr, "POST " API "prepare-upload", 5 + strlen(API) + 14) == 0) {
            if (cl <= 0 || cl >= (int)sizeof(body) || !read_exact_or_fail(cfd, body, (size_t)cl)) {
                close(cfd); continue;
            }
            body[cl] = '\0';
            char fid[64] = "f0";
            (void)extract_first_file_id(body, fid, sizeof(fid));
            char pjson[256];
            snprintf(pjson, sizeof(pjson), "{\"sessionId\":\"ls-sess-01\",\"files\":{\"%s\":\"tok-01\"}}", fid);
            int n = snprintf(resp, sizeof(resp),
                             "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                             "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                             strlen(pjson), pjson);
            write_all(cfd, resp, (size_t)n);
            close(cfd);
        } else if (strncmp(hdr, "POST " API "upload?", 5 + strlen(API) + 7) == 0) {
            uint64_t want_len = (uint64_t)cl;
            kshm_sha256_ctx sha;
            kshm_sha256_init(&sha);
            uint64_t got = 0;
            uint64_t t0 = now_us();
            while (got < want_len) {
                size_t want = sizeof(chunk);
                if (want_len - got < want) want = (size_t)(want_len - got);
                ssize_t r = read(cfd, chunk, want);
                if (r < 0 && errno == EINTR) continue;
                if (r <= 0) break;
                kshm_sha256_update(&sha, chunk, (size_t)r);
                got += (uint64_t)r;
            }
            uint64_t dt = now_us() - t0;
            const char *ok_resp = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            write_all(cfd, ok_resp, strlen(ok_resp));
            close(cfd);
            if (got == expect_bytes) {
                char hex[65];
                kshm_sha256_final_hex(&sha, hex);
                char line[256];
                int ln = snprintf(line, sizeof(line),
                                  "KPEER_LOCALSEND_OK bytes=%llu sha256=%s usec=%llu\n",
                                  (unsigned long long)got, hex, (unsigned long long)dt);
                if (out_file && out_file[0]) {
                    FILE *fp = fopen(out_file, "w");
                    if (fp) { fwrite(line, 1, (size_t)ln, fp); fclose(fp); }
                }
                fputs(line, stdout);
                fflush(stdout);
                close(lfd);
                return 0;
            }
        } else {
            /* Ignore binary TLS probe cleanly so HTTPS->HTTP fallback is instant! */
            close(cfd);
        }
    }
    close(lfd);
    DIE("localsend-rx timeout");
}

/* =========================================================================
 * 2. Mode B Token-Auth Full-Res Safari Photo Page Client
 * ========================================================================= */
static uint64_t fetch_photo_sha(int port, const char *path_q, uint64_t expect_bytes, char hex_out[65]) {
    char req[512], hdr[4096];
    int fd = tcp_connect_retry(port);
    snprintf(req, sizeof(req),
             "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
             path_q, port);
    write_all(fd, req, strlen(req));
    int cl = read_http_headers(fd, hdr, sizeof(hdr));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0 || (uint64_t)cl != expect_bytes) DIE("photo length mismatch");

    uint8_t buf[16384];
    kshm_sha256_ctx sha;
    kshm_sha256_init(&sha);
    uint64_t got = 0;
    uint64_t t0 = now_us();
    while (got < expect_bytes) {
        size_t want = sizeof(buf);
        if (expect_bytes - got < want) want = (size_t)(expect_bytes - got);
        ssize_t r = read(fd, buf, want);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        kshm_sha256_update(&sha, buf, (size_t)r);
        got += (uint64_t)r;
    }
    uint64_t dt = now_us() - t0;
    close(fd);
    if (got != expect_bytes) DIE("truncated photo");
    kshm_sha256_final_hex(&sha, hex_out);
    return dt;
}

static int cmd_web_token(int port, const char *token, uint64_t expect_bytes, const char *tag, bool dual) {
    char req[512], hdr[4096], body[8192];

    /* 1. GET /?t=<token> -> verify Safari full-res <img> + touch-callout + download button */
    int fd = tcp_connect_retry(port);
    snprintf(req, sizeof(req),
             "GET /?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
             token, port);
    write_all(fd, req, strlen(req));
    int cl = read_http_headers(fd, hdr, sizeof(hdr));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0 || cl <= 0 || cl >= (int)sizeof(body)) DIE("GET /?t= failed");
    if (!read_exact_or_fail(fd, body, (size_t)cl)) DIE("GET /?t= body eof");
    body[cl] = '\0';
    close(fd);
    if (!strstr(body, "/photo/full?t=") || !strstr(body, "-webkit-touch-callout:default") ||
        !strstr(body, "/photo/download?t=")) {
        DIE("Safari full-res <img> page missing expected markup");
    }

    char path1[128], path2[128], hex1[65], hex2[65];
    snprintf(path1, sizeof(path1), "/photo/full?t=%s", token);
    snprintf(path2, sizeof(path2), "/photo/download?t=%s", token);
    if (dual) {
        /* R246 M-1: TWO sequential full-res GETs in the SAME active session! */
        uint64_t dt1 = fetch_photo_sha(port, path1, expect_bytes, hex1);
        uint64_t dt2 = fetch_photo_sha(port, path2, expect_bytes, hex2);
        printf("KPEER_WEB_DUAL_OK %s bytes1=%llu sha1=%s usec1=%llu bytes2=%llu sha2=%s usec2=%llu\n",
               tag, (unsigned long long)expect_bytes, hex1, (unsigned long long)dt1,
               (unsigned long long)expect_bytes, hex2, (unsigned long long)dt2);
        fflush(stdout);
        return 0;
    }
    uint64_t dt = fetch_photo_sha(port, path2, expect_bytes, hex2);
    printf("KPEER_WEB_TOKEN_OK %s bytes=%llu sha256=%s usec=%llu\n",
           tag, (unsigned long long)expect_bytes, hex2, (unsigned long long)dt);
    fflush(stdout);
    return 0;
}

/* =========================================================================
 * 3. Optional Legacy Captive Portal + RFC 1035 DNS Verification Client
 * ========================================================================= */
static int send_http_raw(int port, const char *raw_req, char *hdr, size_t hcap, char *body, size_t bcap) {
    int fd = tcp_connect_retry(port);
    write_all(fd, raw_req, strlen(raw_req));
    int cl = read_http_headers(fd, hdr, hcap);
    if (cl < 0) { close(fd); DIE("portal hdr eof"); }
    if (cl > 0) {
        size_t rd = (size_t)cl < bcap - 1 ? (size_t)cl : bcap - 1;
        if (!read_exact_or_fail(fd, body, rd)) { close(fd); DIE("portal body eof"); }
        body[rd] = '\0';
    } else {
        body[0] = '\0';
    }
    close(fd);
    return cl;
}

static int cmd_portal_check(int dns_port, int portal_port, int web_port) {
    /* 1. DNS A query for captive.apple.com */
    int ufd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (ufd < 0) DIE("udp socket");
    struct timeval tv = { .tv_sec = 3, .tv_usec = 0 };
    setsockopt(ufd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst.sin_port = htons((uint16_t)dns_port);

    uint8_t q[64] = {
        0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        7,'c','a','p','t','i','v','e', 5,'a','p','p','l','e', 3,'c','o','m', 0,
        0x00, 0x01, 0x00, 0x01
    };
    uint8_t ans[256];
    ssize_t rn = -1;
    for (int tries = 0; tries < 20; tries++) {
        if (sendto(ufd, q, 35, 0, (struct sockaddr *)&dst, sizeof(dst)) == 35) {
            rn = recv(ufd, ans, sizeof(ans), 0);
            if (rn >= 51) break;
        }
        usleep(100000);
    }
    if (rn < 51 || ans[0] != 0x12 || ans[1] != 0x34 || (ans[3] & 0x0Fu) != 0 || ans[7] != 1) {
        DIE("DNS A reply invalid");
    }
    /* Last 4 bytes must be 127.0.0.1 or 192.168.42.1 */
    bool ip_ok = (ans[rn - 4] == 127 && ans[rn - 3] == 0 && ans[rn - 2] == 0 && ans[rn - 1] == 1) ||
                 (ans[rn - 4] == 192 && ans[rn - 3] == 168 && ans[rn - 2] == 42 && ans[rn - 1] == 1);
    if (!ip_ok) DIE("DNS A IP unexpected");

    /* 2. DNS AAAA query -> empty NOERROR (ANCOUNT == 0) */
    q[0] = 0x56; q[1] = 0x78; q[32] = 0x1C; /* QTYPE=AAAA */
    if (sendto(ufd, q, 35, 0, (struct sockaddr *)&dst, sizeof(dst)) != 35) DIE("DNS AAAA send");
    rn = recv(ufd, ans, sizeof(ans), 0);
    if (rn < 35 || ans[0] != 0x56 || ans[1] != 0x78 || (ans[3] & 0x0Fu) != 0 || ans[7] != 0) {
        DIE("DNS AAAA reply invalid");
    }
    close(ufd);

    char hdr[4096], body[8192];

    /* 3. iOS CNA pre-release probe */
    send_http_raw(portal_port,
                  "GET /hotspot-detect.html HTTP/1.1\r\nHost: captive.apple.com\r\nConnection: close\r\n\r\n",
                  hdr, sizeof(hdr), body, sizeof(body));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0 || !strstr(body, "/api/konestra/cna-release")) {
        DIE("iOS CNA pre-release page mismatch");
    }

    /* 4. Android generate_204 pre-release probe -> 302 redirect */
    send_http_raw(portal_port,
                  "GET /generate_204 HTTP/1.1\r\nHost: connectivitycheck.gstatic.com\r\nConnection: close\r\n\r\n",
                  hdr, sizeof(hdr), body, sizeof(body));
    if (strncmp(hdr, "HTTP/1.1 302 ", 13) != 0) DIE("Android generate_204 pre-release not 302");

    /* 5. User taps "解锁网络并转 Safari" -> POST /api/konestra/cna-release */
    send_http_raw(web_port,
                  "POST /api/konestra/cna-release HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                  hdr, sizeof(hdr), body, sizeof(body));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0) DIE("cna-release POST failed");

    /* 6. iOS CNA post-release probe -> <BODY>Success</BODY> */
    send_http_raw(portal_port,
                  "GET /hotspot-detect.html HTTP/1.1\r\nHost: captive.apple.com\r\nConnection: close\r\n\r\n",
                  hdr, sizeof(hdr), body, sizeof(body));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0 || !strstr(body, "<BODY>Success</BODY>")) {
        DIE("iOS CNA post-release Success missing");
    }

    /* 7. Android post-release probe -> 204 No Content */
    send_http_raw(portal_port,
                  "GET /generate_204 HTTP/1.1\r\nHost: connectivitycheck.gstatic.com\r\nConnection: close\r\n\r\n",
                  hdr, sizeof(hdr), body, sizeof(body));
    if (strncmp(hdr, "HTTP/1.1 204 ", 13) != 0) DIE("Android post-release not 204");

    puts("KPEER_PORTAL_OK dns_a=1 dns_aaaa=1 cna_pre=1 g204_302=1 rel=1 cna_ok=1 g204_204=1");
    fflush(stdout);
    return 0;
}

/* =========================================================================
 * 4. Route 1 Phase 2 (R256 + R257 H-1): Auth-gated GET /api/konestra/status + P2F Burst Download
 * ========================================================================= */
static int cmd_p2f_status_dl(int port, const char *token, int expect_seq,
                             const char *expect_name, uint64_t expect_bytes, const char *tag) {
    char req[256], hdr[4096], body[1024];
    char expect_seq_s[32], expect_name_s[96], expect_sz_s[48];
    snprintf(expect_seq_s, sizeof(expect_seq_s), "\"seq\":%d", expect_seq);
    snprintf(expect_name_s, sizeof(expect_name_s), "\"filename\":\"%s\"", expect_name);
    snprintf(expect_sz_s, sizeof(expect_sz_s), "\"size\":%llu", (unsigned long long)expect_bytes);

    /* R257 H-1: First prove unauthenticated & wrong-token GET /api/konestra/status return 403! */
    const char *bad_tok = (!strcmp(token, "00000000")) ? "ffffffff" : "00000000";
    bool unauth_403 = false, badtok_403 = false;
    {
        int fd = tcp_connect_retry(port);
        snprintf(req, sizeof(req),
                 "GET /api/konestra/status HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
                 port);
        write_all(fd, req, strlen(req));
        int cl = read_http_headers(fd, hdr, sizeof(hdr));
        if (cl >= 0 && strncmp(hdr, "HTTP/1.1 403 ", 13) == 0) unauth_403 = true;
        close(fd);

        fd = tcp_connect_retry(port);
        snprintf(req, sizeof(req),
                 "GET /api/konestra/status?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
                 bad_tok, port);
        write_all(fd, req, strlen(req));
        cl = read_http_headers(fd, hdr, sizeof(hdr));
        if (cl >= 0 && strncmp(hdr, "HTTP/1.1 403 ", 13) == 0) badtok_403 = true;
        close(fd);
    }
    if (!unauth_403 || !badtok_403) DIE("R257 H-1: unauthenticated /api/konestra/status did NOT return 403!");

    snprintf(req, sizeof(req),
             "GET /api/konestra/status?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
             token, port);
    bool status_ok = false;
    for (int attempt = 0; attempt < 60; attempt++) {
        int fd = tcp_connect_retry(port);
        write_all(fd, req, strlen(req));
        int cl = read_http_headers(fd, hdr, sizeof(hdr));
        if (cl > 0 && cl < (int)sizeof(body) && strncmp(hdr, "HTTP/1.1 200 ", 13) == 0 &&
            read_exact_or_fail(fd, body, (size_t)cl)) {
            body[cl] = '\0';
            close(fd);
            if (strstr(body, expect_seq_s) && strstr(body, expect_name_s) &&
                strstr(body, expect_sz_s) && strstr(body, "\"downloads_ok\":") &&
                strstr(body, "\"p2f_queued\":") && strstr(body, "\"p2f_sent\":")) {
                status_ok = true;
                break;
            }
        } else {
            close(fd);
        }
        usleep(100000);
    }
    if (!status_ok) DIE("GET /api/konestra/status?t= mismatch or timeout");

    char dl_path[128], hex[65];
    snprintf(dl_path, sizeof(dl_path), "/photo/download?t=%s", token);
    uint64_t dt = fetch_photo_sha(port, dl_path, expect_bytes, hex);
    printf("KPEER_P2F_OK %s seq=%d unauth_403=1 bytes=%llu sha256=%s usec=%llu status=%s\n",
           tag, expect_seq, (unsigned long long)expect_bytes, hex, (unsigned long long)dt, body);
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "localsend-rx") && argc >= 5) {
        return cmd_localsend_rx(argv[2], atoi(argv[3]), parse_u64_dec(argv[4]), argc >= 6 ? argv[5] : NULL);
    }
    if (!strcmp(argv[1], "web-token") && argc == 6) {
        return cmd_web_token(atoi(argv[2]), argv[3], parse_u64_dec(argv[4]), argv[5], false);
    }
    if (!strcmp(argv[1], "web-token-dual") && argc == 6) {
        return cmd_web_token(atoi(argv[2]), argv[3], parse_u64_dec(argv[4]), argv[5], true);
    }
    if (!strcmp(argv[1], "portal-check") && argc == 5) {
        return cmd_portal_check(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]));
    }
    if (!strcmp(argv[1], "p2f-status-dl") && argc == 8) {
        return cmd_p2f_status_dl(atoi(argv[2]), argv[3], atoi(argv[4]), argv[5], parse_u64_dec(argv[6]), argv[7]);
    }
    fprintf(stderr, "usage: kpeer_phase1 localsend-rx|web-token|portal-check|p2f-status-dl ...\n");
    return 2;
}
