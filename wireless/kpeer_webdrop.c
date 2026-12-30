/* Clean-room WebDrop HTTP loopback receiver for R230 QEMU E2E verification.
 * Links ONLY against stock Z5II LI libc.so.6 + ld-linux-aarch64.so.1.
 * Downloads via WebDrop v2 API, verifies Content-Length, computes FIPS 180-4 SHA-256
 * in memory (0 disk writes), and reports exact bytes + SHA-256 + elapsed microseconds.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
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
#define DIE(msg) do { fprintf(stderr, "KPEER_WD_FAIL line=%d errno=%d: %s\n", __LINE__, errno, msg); exit(3); } while (0)

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static int tcp_connect(int port) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int attempt = 0; attempt < 100; attempt++) {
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
        if (r <= 0) DIE("header eof");
        used += (size_t)r;
        if (used >= 4 && memcmp(hdr + used - 4, "\r\n\r\n", 4) == 0) {
            hdr[used] = '\0';
            const char *cl = strstr(hdr, "\r\nContent-Length: ");
            if (!cl) cl = strstr(hdr, "\r\ncontent-length: ");
            if (!cl) return 0;
            return atoi(cl + 18);
        }
    }
    DIE("header too long");
}

static void read_exact(int fd, char *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, buf + got, len - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) DIE("body eof");
        got += (size_t)r;
    }
}

static bool extract_json_str(const char *json, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    const char *e = strchr(p, '"');
    if (!e || (size_t)(e - p) >= cap) return false;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = '\0';
    return true;
}

static uint64_t parse_u64_dec(const char *s) {
    uint64_t v = 0;
    for (; s && *s >= '0' && *s <= '9'; s++) v = v * 10ULL + (uint64_t)(*s - '0');
    return v;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc < 5 || argc > 6) {
        fprintf(stderr, "usage: kpeer_webdrop <port> <pin> <expect_size> <tag> [min_total_ms]\n");
        return 2;
    }
    int port = atoi(argv[1]);
    const char *pin = argv[2];
    uint64_t expect_size = parse_u64_dec(argv[3]);
    const char *tag = argv[4];
    uint64_t min_total_us = (argc == 6) ? parse_u64_dec(argv[5]) * 1000ULL : 0ULL;

    char req[512], hdr[4096], body[4096];

    /* 1. GET / */
    int fd = tcp_connect(port);
    snprintf(req, sizeof(req),
             "GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nOrigin: http://127.0.0.1:%d\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
             port, port);
    write_all(fd, req, strlen(req));
    int cl = read_http_headers(fd, hdr, sizeof(hdr));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0 || cl <= 0 || cl >= (int)sizeof(body)) DIE("GET / failed");
    read_exact(fd, body, (size_t)cl);
    body[cl] = '\0';
    close(fd);
    if (!strstr(body, "prepare-download")) DIE("missing prepare-download");

    /* 2. POST prepare-download?pin=... */
    fd = tcp_connect(port);
    snprintf(req, sizeof(req),
             "POST %sprepare-download?pin=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nOrigin: http://127.0.0.1:%d\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
             API, pin, port, port);
    write_all(fd, req, strlen(req));
    cl = read_http_headers(fd, hdr, sizeof(hdr));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0 || cl <= 0 || cl >= (int)sizeof(body)) DIE("prepare-download failed");
    read_exact(fd, body, (size_t)cl);
    body[cl] = '\0';
    close(fd);

    char sid[80], fid[80];
    if (!extract_json_str(body, "sessionId", sid, sizeof(sid))) DIE("missing sessionId");
    if (!extract_json_str(body, "id", fid, sizeof(fid))) DIE("missing fileId");

    /* 3. GET download */
    fd = tcp_connect(port);
    snprintf(req, sizeof(req),
             "GET %sdownload?sessionId=%s&fileId=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nOrigin: http://127.0.0.1:%d\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
             API, sid, fid, port, port);
    write_all(fd, req, strlen(req));
    cl = read_http_headers(fd, hdr, sizeof(hdr));
    if (strncmp(hdr, "HTTP/1.1 200 ", 13) != 0 || (uint64_t)cl != expect_size) DIE("download length mismatch");

    uint8_t buf[16384];
    kshm_sha256_ctx sha;
    kshm_sha256_init(&sha);
    uint64_t got = 0;
    uint64_t t0 = now_us();
    while (got < expect_size) {
        size_t want = sizeof(buf);
        if (expect_size - got < want) want = (size_t)(expect_size - got);
        ssize_t r = read(fd, buf, want);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        kshm_sha256_update(&sha, buf, (size_t)r);
        got += (uint64_t)r;
        if (min_total_us > 0 && got < expect_size) {
            uint64_t target_us = (min_total_us * got) / expect_size;
            uint64_t elapsed_us = now_us() - t0;
            if (target_us > elapsed_us) {
                uint64_t sl = target_us - elapsed_us;
                if (sl > 200000ULL) sl = 200000ULL;
                usleep((useconds_t)sl);
            }
        }
    }
    uint64_t dt = now_us() - t0;
    close(fd);
    if (got != expect_size) DIE("truncated download");

    char hex[65];
    kshm_sha256_final_hex(&sha, hex);
    printf("KPEER_WEBDROP_OK %s bytes=%llu sha256=%s usec=%llu\n",
           tag, (unsigned long long)got, hex, (unsigned long long)dt);
    fflush(stdout);
    return 0;
}
