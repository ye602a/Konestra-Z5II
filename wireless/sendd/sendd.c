/* Clean-room Phase 1 konestra-sendd (LocalSend v2 + Full-Res Safari WebDrop
 * + Ephemeral QR Token Auto-Auth + Gateway Unicast Discovery + Optional Legacy Captive Portal).
 * Zero disk buffering (streams 64 KiB chunks directly from pipe/file).
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "json.h"
#include "qr.h"
#include "dns_portal.h"
#ifdef HOST_GNUTLS
#include "host_gnutls.h"
#else
#include "tls.h"
#endif

#define API "/api/localsend/v2/"
#define GROUP "224.0.0.167"
#define LIMIT 8192
#define BLOCK 65536
#define FIT(buf, ...) ((size_t)snprintf(buf, sizeof(buf), __VA_ARGS__) < sizeof(buf))

static volatile sig_atomic_t stopped;
static int listener = -1, portal_listener = -1, dns_fd = -1, replay_sock = -1;
static int idle = 5;
static long long grace_ms = 45000LL;
static long long deadline;
static const char *ip, *peer, *pin_cert, *url_token, *gateway_ip;
static int port = 53317, remote = 53317, gw_port = 53317;
static int portal_port = 80, dns_port = 53;
static unsigned int p2f_seq = 0;
static int p2f_queued = 0, p2f_sent = 0;
static bool portal_mode = false, cna_released = false;
static char info[512], files[512], fid[33], fingerprint[65];

static void stop_now(int sig) { (void)sig; stopped = 1; }

static long long now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(2);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static long long decimal(const char *s, long long max) {
    long long n = 0;
    if (!s || !*s) return -1;
    for (; *s; s++) {
        int d = *s - '0';
        if (d < 0 || d > 9 || n > (max - d) / 10) return -1;
        n = n * 10 + d;
    }
    return n <= max ? n : -1;
}

static void hex(char *out, const unsigned char *bytes, size_t n) {
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", bytes[i]);
}

static void random_hex(char *out, size_t n) {
    unsigned char b[32];
    if (n > sizeof b || getrandom(b, n, 0) != (ssize_t)n) exit(2);
    hex(out, b, n);
}

static struct sockaddr_in endpoint(const char *addr, int p) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)p)};
    if (!addr || inet_pton(AF_INET, addr, &a.sin_addr) != 1 || !a.sin_addr.s_addr ||
        (ntohl(a.sin_addr.s_addr) >> 24) >= 224) exit(2);
    return a;
}

static int bound(int type, int p) {
    int fd = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    struct sockaddr_in a = endpoint(ip, p);
    int one = 1;
    if (fd < 0) return -1;
    if (p) setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(fd, (void *)&a, sizeof a)) { close(fd); return -1; }
    return fd;
}

static void service_dns_once(void) {
    if (dns_fd < 0) return;
    struct sockaddr_in cli;
    socklen_t clen = sizeof cli;
    uint8_t req[512], resp[512];
    ssize_t n = recvfrom(dns_fd, req, sizeof req, MSG_DONTWAIT, (void *)&cli, &clen);
    if (n < 12) return;
    struct sockaddr_in me = endpoint(ip, 0);
    size_t rlen = dns_portal_build_reply(req, (size_t)n, me.sin_addr.s_addr, resp, sizeof resp);
    if (rlen > 0) {
        (void)sendto(dns_fd, resp, rlen, MSG_DONTWAIT, (void *)&cli, clen);
    }
}

static int accept_from(int lfd, struct sockaddr_in *a) {
    if (lfd < 0) return -1;
    socklen_t n = sizeof *a;
    return accept4(lfd, (void *)a, &n, SOCK_NONBLOCK | SOCK_CLOEXEC);
}

static void reject_busy(int lfd) {
    struct sockaddr_in a;
    int fd = accept_from(lfd, &a);
    if (fd < 0) return;
    char trash[1024];
    (void)recv(fd, trash, sizeof trash, MSG_DONTWAIT);
    const char msg[] = "HTTP/1.1 429 Busy\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    (void)send(fd, msg, sizeof msg - 1, MSG_NOSIGNAL);
    close(fd);
}

static bool ready(int fd, short events) {
    long long limit = now() + idle * 1000LL;
    if (limit > deadline) limit = deadline;
    while (!stopped) {
        int left = (int)(limit - now());
        if (left <= 0) return false;
        struct pollfd f[] = {
            {fd, events, 0},
            {fd == listener ? -1 : listener, POLLIN, 0},
            {fd == portal_listener ? -1 : portal_listener, POLLIN, 0},
            {dns_fd, POLLIN, 0},
        };
        int r = poll(f, 4, left);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        if (f[3].revents & POLLIN) service_dns_once();
        if (f[1].revents & POLLIN) reject_busy(listener);
        if (f[2].revents & POLLIN) reject_busy(portal_listener);
        if (f[0].revents) return (f[0].revents & events) != 0;
    }
    return false;
}

#include "source.h"

typedef struct { int fd; SSL *tls; } Conn;
static SSL_CTX *ctx;

static void drop(Conn *c) {
    if (c->tls) SSL_free(c->tls);
    if (c->fd >= 0) close(c->fd);
    *c = (Conn){-1, NULL};
}

static bool again(Conn *c, int r) {
#ifdef HOST_GNUTLS
    return (r == GNUTLS_E_AGAIN || r == GNUTLS_E_INTERRUPTED) &&
           ready(c->fd, gnutls_record_get_direction(c->tls) ? POLLOUT : POLLIN);
#else
    int e = SSL_get_error(c->tls, r);
    if (e == SSL_ERROR_WANT_READ) return ready(c->fd, POLLIN);
    if (e == SSL_ERROR_WANT_WRITE) return ready(c->fd, POLLOUT);
    return false;
#endif
}

static bool dial_target(Conn *c, const char *dst_ip, int dst_port, bool use_tls,
                        const char *expect_sha256, char out_cert_sha[65]) {
    struct sockaddr_in a = endpoint(dst_ip, dst_port);
    c->fd = bound(SOCK_STREAM, 0);
    if (c->fd < 0) return false;
    if (connect(c->fd, (void *)&a, sizeof a)) {
        int e = 0; socklen_t n = sizeof e;
        if (errno != EINPROGRESS || !ready(c->fd, POLLOUT) ||
            getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &e, &n) || e) return false;
    }
    int snd = 131072;
    (void)setsockopt(c->fd, SOL_SOCKET, SO_SNDBUF, &snd, sizeof snd);
    if (!use_tls) return true;

    unsigned char d[64];
    char actual[65];
#ifdef HOST_GNUTLS
    if (!ctx && gnutls_certificate_allocate_credentials(&ctx) < 0) return false;
    if (gnutls_init(&c->tls, GNUTLS_CLIENT | GNUTLS_NONBLOCK) < 0) return false;
    if (gnutls_priority_set_direct(c->tls, "NORMAL:-VERS-ALL:+VERS-TLS1.3:+VERS-TLS1.2", NULL) < 0 ||
        gnutls_credentials_set(c->tls, GNUTLS_CRD_CERTIFICATE, ctx) < 0) return false;
    gnutls_transport_set_int2(c->tls, c->fd, c->fd);
    int rc;
    while ((rc = gnutls_handshake(c->tls)) != 0) if (!again(c, rc)) return false;
    unsigned count = 0; size_t n = sizeof d;
    const Datum *chain = gnutls_certificate_get_peers(c->tls, &count);
    if (!count || !chain || gnutls_fingerprint(gnutls_digest_get_id("SHA256"), chain, d, &n) < 0 || n != 32)
        return false;
#else
    if (!ctx) {
        ctx = SSL_CTX_new(TLS_client_method());
        if (!ctx || !SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION)) return false;
    }
    c->tls = SSL_new(ctx);
    if (!c->tls || !SSL_set_fd(c->tls, c->fd)) return false;
    int r;
    while ((r = SSL_connect(c->tls)) != 1) if (!again(c, r)) return false;
    X509 *x = SSL_get_peer_certificate(c->tls);
    unsigned n = 0;
    bool ok = x && X509_digest(x, EVP_sha256(), d, &n) == 1 && n == 32;
    X509_free(x);
    if (!ok) return false;
#endif
    hex(actual, d, 32);
    if (out_cert_sha) memcpy(out_cert_sha, actual, 65);
    if (expect_sha256 && strcasecmp(actual, expect_sha256)) {
        fputs("certificate mismatch\n", stderr);
        return false;
    }
    return true;
}

static int io(Conn *c, void *p, int n, bool wr) {
    while (!stopped && now() < deadline) {
        if (c->tls) {
            int r = wr ? SSL_write(c->tls, p, n) : SSL_read(c->tls, p, n);
            if (r > 0) return r;
            if (!again(c, r)) return -1;
        } else {
            if (!ready(c->fd, wr ? POLLOUT : POLLIN)) return -1;
            int r = wr ? (int)send(c->fd, p, (size_t)n, MSG_NOSIGNAL)
                       : (int)recv(c->fd, p, (size_t)n, 0);
            if (r < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            return r;
        }
    }
    return -1;
}

static bool exact(Conn *c, void *p, size_t n, bool wr) {
    while (n) {
        int r = io(c, p, (int)(n > 65536 ? 65536 : n), wr);
        if (r <= 0) return false;
        n -= (size_t)r;
        p = (char *)p + r;
    }
    return true;
}

static bool say(Conn *c, const char *s) { return exact(c, (void *)s, strlen(s), true); }

static bool transfer(Conn *c, SendSource *s) {
    unsigned char b[BLOCK];
    uint64_t sent = 0;
    while (sent < s->size && !stopped && now() < deadline) {
        size_t want = s->size - sent > BLOCK ? BLOCK : (size_t)(s->size - sent), have = 0;
        while (have < want) {
            ssize_t r = s->pull(s, b + have, want - have);
            if (r <= 0) {
                if (s->release) s->release(s, false);
                return false;
            }
            have += (size_t)r;
        }
        bool ok = s->check(s) && exact(c, b, want, true);
        if (s->release) s->release(s, ok);
        if (!ok) return false;
        sent += want;
    }
    if (sent != s->size || !s->check(s)) return false;
    fprintf(stderr, "sent=%llu blocks=%llu tail=%llu\n", (unsigned long long)sent,
            (unsigned long long)((sent + BLOCK - 1) / BLOCK), (unsigned long long)(sent % BLOCK));
    return true;
}

typedef struct { char h[LIMIT + 1]; int len; bool chunk; char host[128]; } Headers;

static int line(Conn *c, char *p, int cap) {
    for (int i = 0; i < cap - 1; i++) {
        if (!exact(c, p + i, 1, false) || !p[i]) return -1;
        if (p[i] == '\n') {
            if (i == 0 || p[i - 1] != '\r') return -1;
            p[i - 1] = 0;
            return i + 1;
        }
        if (i && p[i - 1] == '\r') return -1;
    }
    return -2;
}

static int headers(Conn *c, Headers *h, bool response) {
    h->chunk = false;
    h->len = -1;
    h->host[0] = '\0';
    int used = line(c, h->h, LIMIT);
    if (used < 0) return used;
    for (;;) {
        char *p = h->h + used;
        int n = line(c, p, LIMIT - used);
        if (n < 0) return n;
        used += n;
        if (!*p) break;
        char *v = strchr(p, ':');
        if (!v || v == p) return -1;
        *v++ = 0;
        if (strpbrk(p, " \t")) return -1;
        while (*v == ' ' || *v == '\t') v++;
        if (!strcasecmp(p, "Content-Length")) {
            if (h->len >= 0 || h->chunk || (h->len = (int)decimal(v, LIMIT)) < 0) return -1;
        } else if (!strcasecmp(p, "Transfer-Encoding")) {
            if (!response || h->chunk || h->len >= 0 || strcasecmp(v, "chunked")) return -1;
            h->chunk = true;
        } else if (!strcasecmp(p, "Host")) {
            snprintf(h->host, sizeof h->host, "%.127s", v);
        } else if (!response && !strcasecmp(p, "Origin")) {
            char origin[80], simple[80], p_origin[80];
            snprintf(origin, sizeof origin, "http://%s:%d", ip, port);
            snprintf(simple, sizeof simple, "http://%s", ip);
            snprintf(p_origin, sizeof p_origin, "http://%s:%d", ip, portal_port);
            bool ok_orig = !strcmp(origin, v) ||
                           ((port == 80 || portal_mode) && !strcmp(simple, v)) ||
                           (portal_mode && (!strcmp(p_origin, v) ||
                                            !strcmp("http://z5.cam", v) ||
                                            !strcmp("http://captive.apple.com", v)));
            if (!ok_orig) return -1;
        }
    }
    return 0;
}

static int response_body(Conn *c, char *out) {
    Headers h;
    if (headers(c, &h, true) || strncmp(h.h, "HTTP/1.", 7) || strlen(h.h) < 12 || h.h[8] != ' ' ||
        (h.h[12] && h.h[12] != ' ')) return -1;
    h.h[12] = 0;
    int status = (int)decimal(h.h + 9, 999);
    if (status < 200 || status >= 300) return status;
    int n = 0;
    if (h.chunk) {
        for (int k = 0;; k++) {
            char size[24], sep[3];
            if (k > 128 || line(c, size, sizeof size) < 0 || !*size ||
                strspn(size, "0123456789abcdefABCDEF") != strlen(size)) return -1;
            unsigned a = 0;
            for (char *p = size; *p; p++) {
                if (a > LIMIT / 16) return -1;
                a = a * 16 + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : tolower((unsigned char)*p) - 'a' + 10);
            }
            if (a > (unsigned)(LIMIT - n) || !exact(c, out + n, a, false) || line(c, sep, 3) != 2) return -1;
            if (!a) break;
            n += (int)a;
        }
    } else if (h.len >= 0) {
        if (!exact(c, out, (size_t)h.len, false)) return -1;
        n = h.len;
    } else if (status != 204) {
        while (n < LIMIT) {
            int r = io(c, out + n, LIMIT - n, false);
            if (r < 0) return -1;
            if (!r) break;
            n += r;
        }
        if (n == LIMIT) return -1;
    }
    if (memchr(out, 0, (size_t)n)) return -1;
    out[n] = 0;
    return status;
}

static bool post_to(const char *dst_ip, int dst_port, bool use_tls, const char *expect_sha,
                    const char *route, const char *body, SendSource *s, char *out, char out_sha[65]) {
    Conn c = {-1, NULL};
    char h[1536];
    unsigned long long len = s ? s->size : (unsigned long long)strlen(body);
    bool ok = FIT(h, "POST " API "%s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n"
                  "Content-Type: %s\r\nContent-Length: %llu\r\n\r\n",
                  route, dst_ip, dst_port,
                  s ? "application/octet-stream" : "application/json", len)
              && dial_target(&c, dst_ip, dst_port, use_tls, expect_sha, out_sha)
              && say(&c, h)
              && (s ? transfer(&c, s) : say(&c, body));
    int status = ok ? response_body(&c, out) : -1;
    drop(&c);
    if (status < 200 || status >= 300) {
        fprintf(stderr, "request failed status=%d\n", status);
        return false;
    }
    return true;
}

static bool post(const char *route, const char *body, SendSource *s, char *out) {
    return post_to(peer, remote, pin_cert != NULL, pin_cert, route, body, s, out, NULL);
}

static bool reply_extra(Conn *c, int code, const char *reason, const char *type,
                        const char *extra_hdr, const char *body) {
    char h[768];
    size_t blen = body ? strlen(body) : 0;
    if (!FIT(h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
             "Connection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"
             "Content-Security-Policy: default-src 'none'; img-src 'self'; script-src 'unsafe-inline'; "
             "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'\r\n%s\r\n",
             code, reason, type, blen, extra_hdr ? extra_hdr : "")) return false;
    if (!say(c, h)) return false;
    return blen ? say(c, body) : true;
}

static bool reply(Conn *c, int code, const char *type, const char *body) {
    return reply_extra(c, code, code == 200 ? "OK" : "Rejected", type, NULL, body);
}

static void reject(Conn *c, int code) { reply(c, code, "text/plain", "Rejected\n"); }

static char *request(Conn *c, Headers *h) {
    int r = headers(c, h, false);
    if (r < 0) { reject(c, r == -2 ? 431 : 400); return NULL; }
    char *end = strrchr(h->h, ' ');
    if (!end || (strcmp(end, " HTTP/1.1") && strcmp(end, " HTTP/1.0"))) {
        reject(c, 400);
        return NULL;
    }
    *end = 0;
    return h->h;
}

/* Bare-IP PIN page (100% backward-compatible with kpeer_webdrop + manual browser entry). */
static const char pin_page[] =
"<!doctype html><html lang=zh><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>Konestra · 原图</title><style>body{margin:10vh auto;padding:1rem;max-width:26rem;"
"background:#12191c;color:#f2f6f6;font:17px/1.6 system-ui;overflow-wrap:anywhere}"
"button,input,a{display:block;margin:1rem 0;border:0;border-radius:.6rem;padding:.8rem;font:inherit}"
"button,a{background:#9af2cb;color:#142621;text-decoration:none;text-align:center}[hidden]{display:none}</style>"
"<small>KONESTRA / Z5II</small><h1>接收原图<br>Original photo</h1>"
"<form id=f><input id=p inputmode=numeric type=password maxlength=8 autocomplete=off placeholder='PIN（8位数字 / 8-digit PIN）'>"
"<button>请求接收 · Request</button></form><p id=m></p><a hidden id=d>下载原件 · Download Original</a>"
"<script>const $=id=>document.getElementById(id);$('f').onsubmit=async e=>{e.preventDefault();"
"let q=new URLSearchParams(),sid=sessionStorage.getItem('sid');if($('p').value)q.set('pin',$('p').value);"
"else if(sid)q.set('sessionId',sid);try{let r=await fetch('" API "prepare-download'+(q.toString()?'?'+q:''),{method:'POST'});"
"if(!r.ok)throw Error();let j=await r.json(),x=Object.values(j.files)[0];sessionStorage.setItem('sid',j.sessionId);"
"$('m').textContent=x.fileName+' · '+x.fileName.split('.').pop().toUpperCase()+' · '+x.size+' B';"
"$('d').href='" API "download?'+new URLSearchParams({sessionId:j.sessionId,fileId:x.id});"
"$('d').hidden=false;$('f').hidden=true}catch{sessionStorage.removeItem('sid');"
"$('m').textContent='请求失败，请检查 PIN 或会话 · Check PIN or session'}}</script></html>";

static bool send_safari_token_page(Conn *c, const SendSource *s, const char *tok, bool is_cna) {
    char body[4096];
    const char *ext = strrchr(s->name, '.');
    bool is_jpg = ext && (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg"));
    char full_url[128];
    snprintf(full_url, sizeof full_url, "http://%s:%d/?t=%s", ip, port, tok);

    if (is_cna) {
        /* R238 §5.3 iOS CNA + Android Captive Portal page (intentionally NO 'Success' token!) */
        if (!FIT(body,
            "<!doctype html><html lang=zh><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
            "<title>Konestra Z5II</title><style>body{margin:4vh auto;padding:1rem;max-width:26rem;"
            "background:#12191c;color:#f2f6f6;font:16px/1.55 system-ui;overflow-wrap:anywhere}"
            "button,a{display:block;width:100%%;box-sizing:border-box;margin:.8rem 0;border:0;border-radius:.7rem;padding:.9rem;font:600 16px system-ui;text-align:center;text-decoration:none}"
            ".pri{background:#9af2cb;color:#142621}.sec{background:#26363d;color:#eef6f8}.hint{color:#a8bec5;font-size:14px}</style>"
            "<small>KONESTRA Z5II · 5GHz</small><h2>%s (%llu B)</h2>"
            "<a class=pri href='http://%s:%d/photo/download?t=%s' download='%s'>Android 一键下载原图 · Download Original</a>"
            "<button class=sec id=rel>iOS 解锁网络并转 Safari · Unlock Wi-Fi for Safari</button>"
            "<p class=hint id=st>iPhone 点上方按钮后，右上角将变为「完成」，切至 Safari 打开：<br><code>%s</code></p>"
            "<script>document.getElementById('rel').onclick=async()=>{try{"
            "await fetch('/api/konestra/cna-release',{method:'POST'});"
            "document.getElementById('st').textContent='已解锁网络，请点右上角「完成」并在 Safari 打开 %s';}"
            "catch{}};</script></html>",
            s->name, (unsigned long long)s->size, ip, port, tok, s->name, full_url, full_url)) return false;
        return reply(c, 200, "text/html; charset=utf-8", body);
    }

    /* Full-Res Safari Photo Page (R238 §5.3): inline full-res <img> with -webkit-touch-callout:default
     * PLUS explicit download button for Android / NEF / HIF!
     */
    const char *img_block = is_jpg
        ? "<p class=tip>长按照片 → 存储到照片<br><small>Long-press photo → Save to Photos</small></p>"
          "<img src='/photo/full?t="
        : "<p class=tip>原始格式文件请点击下方按钮保存<br><small>Tap below to save RAW / HEIF original</small></p>";
    const char *img_tail = is_jpg
        ? "' alt='Z5II Photo' style='-webkit-touch-callout:default;max-width:100%;height:auto;border-radius:12px;display:block;margin:.8rem 0'>"
        : "";
    char feed_block[768];
    if (p2f_seq > 0u) {
        snprintf(feed_block, sizeof feed_block,
                 "<p class=tip id=p2f>Protect/Star-to-Fly #%u · 待传 %d · 已飞 %d（自动刷新）</p>"
                 "<script>(function(){var cur=%u;setInterval(async function(){try{"
                 "var r=await fetch('/api/konestra/status?t=%s');if(!r.ok)return;"
                 "var j=await r.json();if(j.seq&&j.seq!==cur)location.reload();"
                 "var el=document.getElementById('p2f');"
                 "if(el)el.textContent='Protect/Star-to-Fly #'+j.seq+' · 待传 '+j.p2f_queued+' · 已飞 '+j.p2f_sent;"
                 "}catch(e){}},1500);})();</script>",
                 p2f_seq, p2f_queued, p2f_sent, p2f_seq, tok);
    } else {
        feed_block[0] = '\0';
    }
    if (!FIT(body,
        "<!doctype html><html lang=zh><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>Konestra · %s</title><style>body{margin:3vh auto;padding:1rem;max-width:32rem;"
        "background:#12191c;color:#f2f6f6;font:16px/1.5 system-ui;overflow-wrap:anywhere}"
        ".tip{background:#1d2b31;border-left:4px solid #9af2cb;padding:.7rem .9rem;border-radius:.5rem}"
        "a.btn{display:block;margin:1rem 0;border-radius:.7rem;padding:.9rem;background:#9af2cb;color:#142621;"
        "font-weight:600;text-align:center;text-decoration:none}</style>"
        "<small>KONESTRA / Z5II · %s (%llu B)</small>"
        "%s%s%s%s"
        "<a class=btn href='/photo/download?t=%s' download='%s'>下载原件 · Download Original</a>"
        "</html>",
        s->name, s->name, (unsigned long long)s->size,
        feed_block, img_block, is_jpg ? tok : "", img_tail,
        tok, s->name)) return false;
    return reply(c, 200, "text/html; charset=utf-8", body);
}

typedef struct { char *pin, *sid, *id, *tok; } Query;

static bool query(char *p, Query *q) {
    while (p) {
        char *k = strsep(&p, "&"), *v = strchr(k, '=');
        if (!v || !v[1]) return false;
        *v++ = 0;
        char **dest = !strcmp(k, "pin") ? &q->pin
                    : !strcmp(k, "sessionId") ? &q->sid
                    : !strcmp(k, "fileId") ? &q->id
                    : !strcmp(k, "t") ? &q->tok : NULL;
        if (!dest || *dest || strspn(v, "0123456789abcdefABCDEF") != strlen(v)) return false;
        *dest = v;
    }
    return true;
}

static bool listen_here(void) {
    listener = bound(SOCK_STREAM, port);
    if (listener < 0 || listen(listener, 4) != 0) return false;
    if (portal_mode) {
        if (portal_port > 0 && portal_port != port) {
            portal_listener = bound(SOCK_STREAM, portal_port);
            if (portal_listener >= 0) (void)listen(portal_listener, 4);
        }
        if (dns_port > 0) {
            dns_fd = bound(SOCK_DGRAM, dns_port);
        }
    }
    return true;
}

static bool is_captive_probe(const char *path, const char *host, int *probe_kind) {
    if (!strcmp(path, "GET /hotspot-detect.html") ||
        !strcmp(path, "GET /library/test/success.html") ||
        (host && !strncasecmp(host, "captive.apple.com", 17))) {
        *probe_kind = 1; /* Apple CNA */
        return true;
    }
    if (!strcmp(path, "GET /generate_204") || !strcmp(path, "GET /gen_204")) {
        *probe_kind = 2; /* Android */
        return true;
    }
    if (!strcmp(path, "GET /connecttest.txt") || !strcmp(path, "GET /ncsi.txt")) {
        *probe_kind = 3; /* Windows */
        return true;
    }
    return false;
}

static bool stream_photo_response(Conn *c, SendSource *s, bool inline_img) {
    char head[512];
    if (!s->check(s)) { reject(c, 410); return false; }
    const char *ext = strrchr(s->name, '.');
    bool is_jpg = ext && (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg"));
    bool ok;
    if (inline_img && is_jpg) {
        ok = FIT(head,
                 "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\n"
                 "Content-Disposition: inline; filename=\"%s\"\r\nContent-Length: %llu\r\n"
                 "Connection: close\r\nCache-Control: no-store\r\n\r\n",
                 s->name, (unsigned long long)s->size);
    } else {
        ok = FIT(head,
                 "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\nContent-Length: %llu\r\n"
                 "Connection: close\r\nCache-Control: no-store\r\n\r\n",
                 s->name, (unsigned long long)s->size);
    }
    return ok && say(c, head) && transfer(c, s);
}

/* R246 M-1: Request a fresh photo stream for Safari 2nd GET (/photo/full -> /photo/download)
 * via lseek(0) for --file OR SCM_RIGHTS fresh pipe fd over replay_sock for --pipe! */
static bool rewind_source(SendSource *s) {
    Local *l = (Local *)s->state;
    if (!l) return false;
    if (l->path) {
        return lseek(l->fd, 0, SEEK_SET) == 0;
    }
    if (replay_sock < 0) return false;
    char req = 'R';
    ssize_t w = write(replay_sock, &req, 1);
    if (w != 1) return false;
    struct pollfd pf = { .fd = replay_sock, .events = POLLIN };
    if (poll(&pf, 1, 15000) <= 0 || !(pf.revents & POLLIN)) return false;
    char ack = 0;
    struct iovec iov = { .iov_base = &ack, .iov_len = 1 };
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
    ssize_t r = recvmsg(replay_sock, &msg, 0);
    if (r != 1 || ack != 'K') return false;
    int new_fd = -1;
    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS &&
            cm->cmsg_len >= CMSG_LEN(sizeof(int))) {
            memcpy(&new_fd, CMSG_DATA(cm), sizeof(int));
            break;
        }
    }
    if (new_fd < 0) return false;
    if (l->fd >= 0) close(l->fd);
    l->fd = new_fd;
    return true;
}

static bool web(SendSource *s, bool use_pin, bool qr) {
    char sid[33] = {0}, pin[9] = {0}, url[96];
    struct in_addr owner = {0};
    int tries = 0;
    bool stream_consumed = false;
    bool delivered_once = false;
    int replays_used = 0;
    int downloads_ok = 0;
    if (!listen_here()) return false;
    if (use_pin) {
        uint32_t n;
        do { if (getrandom(&n, sizeof n, 0) != sizeof n) return false; } while (n >= 4200000000U);
        snprintf(pin, sizeof pin, "%08u", n % 100000000U);
        printf("PIN %s\n", pin);
    }
    if (url_token && url_token[0]) {
        if (!FIT(url, "http://%s:%d/?t=%s", ip, port, url_token)) return false;
    } else {
        if (!FIT(url, "http://%s:%d", ip, port)) return false;
    }
    if (qr) {
        char base_url[64];
        snprintf(base_url, sizeof base_url, "http://%s:%d", ip, port);
        qr_print(base_url);
    }
    printf("URL %s\n", url);
    fflush(stdout);

    long long sess_deadline = deadline;
    while (!stopped && now() < deadline) {
        int left = (int)(deadline - now());
        if (left <= 0) break;
        if (left > idle * 1000) left = idle * 1000;
        struct pollfd pf[3] = {
            {listener, POLLIN, 0},
            {portal_listener, POLLIN, 0},
            {dns_fd, POLLIN, 0},
        };
        int pr = poll(pf, 3, left);
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) continue;
        if (pf[2].revents & POLLIN) service_dns_once();

        int accept_lfd = -1;
        bool on_portal = false;
        if (pf[0].revents & POLLIN) { accept_lfd = listener; }
        else if (pf[1].revents & POLLIN) { accept_lfd = portal_listener; on_portal = true; }
        else continue;

        struct sockaddr_in a;
        Conn c = {accept_from(accept_lfd, &a), NULL};
        if (c.fd < 0) continue;
        int snd = 131072;
        (void)setsockopt(c.fd, SOL_SOCKET, SO_SNDBUF, &snd, sizeof snd);

        Headers h;
        Query q = {0};
        long long end = deadline;
        if (deadline > now() + idle * 1000LL) deadline = now() + idle * 1000LL;
        char *path = request(&c, &h);
        deadline = end;
        if (!path) { drop(&c); continue; }
        char *p = strchr(path, '?');
        if (p) *p++ = 0;

        /* 1. Optional Legacy Captive Portal probes & CNA release endpoint */
        int pkind = 0;
        if (portal_mode && !strcmp(path, "POST /api/konestra/cna-release")) {
            cna_released = true;
            char jresp[256];
            snprintf(jresp, sizeof jresp, "{\"released\":true,\"url\":\"%s\"}", url);
            reply(&c, 200, "application/json", jresp);
            drop(&c);
            continue;
        }
        if (portal_mode && is_captive_probe(path, h.host, &pkind)) {
            if (pkind == 1) { /* Apple CNA */
                if (cna_released) {
                    reply(&c, 200, "text/html; charset=utf-8",
                          "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
                } else {
                    send_safari_token_page(&c, s, url_token ? url_token : "", true);
                }
            } else if (pkind == 2) { /* Android */
                if (cna_released) {
                    reply_extra(&c, 204, "No Content", "text/plain", NULL, "");
                } else {
                    char loc[160];
                    snprintf(loc, sizeof loc, "Location: %s\r\n", url);
                    reply_extra(&c, 302, "Found", "text/plain", loc, "Redirecting\n");
                }
            } else { /* Windows */
                if (cna_released) {
                    reply(&c, 200, "text/plain", "Microsoft Connect Test");
                } else {
                    char loc[160];
                    snprintf(loc, sizeof loc, "Location: %s\r\n", url);
                    reply_extra(&c, 302, "Found", "text/plain", loc, "Redirecting\n");
                }
            }
            drop(&c);
            continue;
        }

        if (h.len > 0 || !query(p, &q)) {
            reject(&c, 400);
        } else if (!strcmp(path, "GET /api/konestra/status")) {
            /* R257 H-1: Enforce strict auth gate (--peer IP + url_token OR sessionId+owner)! */
            bool peer_ok = (!peer || a.sin_addr.s_addr == endpoint(peer, 0).sin_addr.s_addr);
            bool auth_ok = false;
            if (url_token && url_token[0]) {
                auth_ok = (q.tok && !strcasecmp(q.tok, url_token));
            } else {
                auth_ok = (*sid && q.sid && !strcmp(q.sid, sid) && owner.s_addr == a.sin_addr.s_addr);
            }
            if (!peer_ok || !auth_ok) {
                reject(&c, 403);
            } else {
                char jstat[384];
                if (FIT(jstat,
                        "{\"seq\":%u,\"filename\":\"%s\",\"size\":%llu,"
                        "\"downloads_ok\":%d,\"p2f_queued\":%d,\"p2f_sent\":%d}",
                        p2f_seq, s->name, (unsigned long long)s->size,
                        downloads_ok, p2f_queued, p2f_sent)) {
                    reply(&c, 200, "application/json", jstat);
                } else {
                    reject(&c, 500);
                }
            }
        } else if (!strcmp(path, "GET /") && !p) {
            if (on_portal && portal_mode && url_token && url_token[0]) {
                send_safari_token_page(&c, s, url_token, false);
            } else {
                reply(&c, 200, "text/html; charset=utf-8", pin_page);
            }
        } else if (!strcmp(path, "GET /") && q.tok && url_token && !strcasecmp(q.tok, url_token)) {
            send_safari_token_page(&c, s, url_token, false);
        } else if (!strcmp(path, "GET /photo/full") && q.tok && url_token && !strcasecmp(q.tok, url_token)) {
            /* R253 M-1: Restore full session deadline before rewind/streaming so grace cap never truncates active GET! */
            deadline = sess_deadline;
            if (stream_consumed) {
                if (replays_used >= 3 || !rewind_source(s)) {
                    reject(&c, 410);
                    drop(&c);
                    return delivered_once;
                }
                replays_used++;
            }
            bool ok = stream_photo_response(&c, s, true);
            drop(&c);
            if (!ok) return delivered_once;
            stream_consumed = true;
            delivered_once = true;
            downloads_ok++;
            /* R246 M-1 + R248 M-1 + R253 M-1: Re-arm post-delivery grace window capped by sess_deadline. */
            Local *loc = (Local *)s->state;
            if ((replay_sock >= 0 || (loc && loc->path)) && replays_used < 3) {
                if (replay_sock >= 0) {
                    char done_b = 'D';
                    if (write(replay_sock, &done_b, 1) != 1) { /* ignore notify error */ }
                }
                long long grace = now() + grace_ms;
                deadline = (sess_deadline < grace) ? sess_deadline : grace;
                continue;
            }
            return true;
        } else if (!strcmp(path, "GET /photo/download") && q.tok && url_token && !strcasecmp(q.tok, url_token)) {
            /* R253 M-1: Restore full session deadline before rewind/streaming so slow download crosses grace safely! */
            deadline = sess_deadline;
            if (stream_consumed) {
                if (replays_used >= 3 || !rewind_source(s)) {
                    reject(&c, 410);
                    drop(&c);
                    return delivered_once;
                }
                replays_used++;
            }
            bool ok = stream_photo_response(&c, s, false);
            drop(&c);
            if (ok) downloads_ok++;
            if (ok && replay_sock >= 0) {
                char done_b = 'D';
                if (write(replay_sock, &done_b, 1) != 1) { /* ignore notify error */ }
            }
            return ok || delivered_once;
        } else if (peer && a.sin_addr.s_addr != endpoint(peer, 0).sin_addr.s_addr) {
            reject(&c, 403);
        } else if (*sid && owner.s_addr != a.sin_addr.s_addr) {
            reject(&c, 409);
        } else if (!strcmp(path, "POST " API "prepare-download") && !q.id) {
            if (*sid && (!q.sid || strcmp(q.sid, sid) || q.pin)) reject(&c, 409);
            else if (!*sid && q.sid) reject(&c, 403);
            else if (!*sid && (use_pin ? (!q.pin || strcmp(q.pin, pin)) : q.pin != NULL)) {
                reject(&c, q.pin ? 403 : 401);
                if (q.pin) tries++;
            } else if (!s->check(s)) {
                reject(&c, 410); drop(&c); return false;
            } else {
                if (!*sid) { random_hex(sid, 16); owner = a.sin_addr; memset(pin, 0, sizeof pin); }
                char result[1280];
                if (!FIT(result, "{\"info\":%s,\"sessionId\":\"%s\",\"files\":%s}", info, sid, files) ||
                    !reply(&c, 200, "application/json", result)) { drop(&c); return false; }
            }
        } else if (!strcmp(path, "GET " API "download")) {
            if (!*sid || !q.sid || !q.id || q.pin || strcmp(q.sid, sid) || strcmp(q.id, fid)) {
                reject(&c, 403);
            } else {
                bool ok = stream_photo_response(&c, s, false);
                drop(&c);
                return ok;
            }
        } else {
            reject(&c, 404);
        }
        drop(&c);
        if (tries >= 3) return false;
    }
    return delivered_once;
}

static void sanitize_token_field(const char *in, char *out, size_t cap, const char *fallback) {
    size_t n = 0;
    if (in) {
        for (size_t i = 0; in[i] && n + 1 < cap; i++) {
            unsigned char ch = (unsigned char)in[i];
            if (ch == ' ' || ch == '\t') out[n++] = '_';
            else if (ch >= 0x21u && ch <= 0x7Eu) out[n++] = (char)ch;
        }
    }
    if (n == 0) {
        snprintf(out, cap, "%s", fallback);
    } else {
        out[n] = '\0';
    }
}

static void extract_raw_json_str(const Json *j, const char *name, char *out, size_t cap, const char *fallback) {
    int i = field((Json *)j, -1, name);
    if (i < 0 || *j->a[i].v != '"' || j->a[i].n < 2) {
        snprintf(out, cap, "%s", fallback);
        return;
    }
    char tmp[64];
    size_t len = j->a[i].n - 2;
    if (len >= sizeof tmp) len = sizeof tmp - 1;
    memcpy(tmp, j->a[i].v + 1, len);
    tmp[len] = '\0';
    sanitize_token_field(tmp, out, cap, fallback);
}

static int identity_full(const char *body, char *fp, char *proto, char *alias, size_t acap,
                         char *model, size_t mcap, bool direct, int default_port, const char *default_proto) {
    Json j;
    if (!parse(&j, body) || !string_field(&j, -1, "fingerprint", fp, 129)) return -1;
    if (direct && field(&j, -1, "protocol") < 0) {
        snprintf(proto, 8, "%s", default_proto ? default_proto : (pin_cert ? "https" : "http"));
    } else if (!string_field(&j, -1, "protocol", proto, 8) ||
               (strcmp(proto, "http") && strcmp(proto, "https"))) {
        return -1;
    }
    if (alias && acap) extract_raw_json_str(&j, "alias", alias, acap, "Device");
    if (model && mcap) extract_raw_json_str(&j, "deviceModel", model, mcap, "Peer");
    int i = field(&j, -1, "port");
    if (direct && i < 0) return default_port;
    if (i < 0 || j.a[i].n > 5) return -1;
    char number[6] = {0};
    memcpy(number, j.a[i].v, j.a[i].n);
    return (int)decimal(number, 65535);
}

/* R237 §3.2: Direct unicast POST /api/localsend/v2/register to DHCP default gateway
 * (pierces iOS/Android Personal Hotspot UDP multicast blocking!).
 */
static void probe_gateway_unicast(const char *gw, int gport) {
    if (!gw || !*gw || gport < 1) return;
    char out[LIMIT + 1], fp[129], proto[8], alias[32], model[24], cert_sha[65];
    long long saved_dl = deadline;
    long long probe_dl = now() + 450LL;
    if (probe_dl < deadline) deadline = probe_dl;

    /* Try HTTPS first (standard LocalSend v2 mobile default), then HTTP fallback */
    bool got = false;
    cert_sha[0] = '\0';
    if (post_to(gw, gport, true, NULL, "register", info, NULL, out, cert_sha)) {
        int p = identity_full(out, fp, proto, alias, sizeof alias, model, sizeof model,
                              true, gport, "https");
        if (p > 0 && strcmp(fp, fingerprint) != 0) {
            const char *use_fp = cert_sha[0] ? cert_sha : fp;
            printf("FOUND %s %d https %s %s %s\n", gw, p, use_fp, alias, model);
            fflush(stdout);
            got = true;
        }
    }
    if (!got && !stopped) {
        deadline = saved_dl;
        probe_dl = now() + 700LL;
        if (probe_dl < deadline) deadline = probe_dl;
        if (post_to(gw, gport, false, NULL, "register", info, NULL, out, NULL)) {
            int p = identity_full(out, fp, proto, alias, sizeof alias, model, sizeof model,
                                  true, gport, "http");
            if (p > 0 && strcmp(fp, fingerprint) != 0) {
                printf("FOUND %s %d http %s %s %s\n", gw, p, fp, alias, model);
                fflush(stdout);
            }
        }
    }
    deadline = saved_dl;
}

static bool discover(void) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), one = 1;
    if (fd < 0) return false;
    struct sockaddr_in group = {.sin_family = AF_INET, .sin_port = htons(53317)};
    inet_pton(AF_INET, GROUP, &group.sin_addr);
    struct ip_mreq membership = {group.sin_addr, endpoint(ip, 0).sin_addr};
    char announce[640];
    int unicast = bound(SOCK_DGRAM, port);
    bool mcast_ok = false;
    bool ok = unicast >= 0 && listen_here() &&
              FIT(announce, "%.*s,\"announce\":true}", (int)strlen(info) - 1, info);
    if (ok) {
        mcast_ok = !setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) &&
                   !bind(fd, (void *)&group, sizeof group) &&
                   !setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, sizeof membership) &&
                   !setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &membership.imr_interface, sizeof(struct in_addr)) &&
                   sendto(fd, announce, strlen(announce), 0, (void *)&group, sizeof group) == (ssize_t)strlen(announce);
        /* Even if multicast fails (e.g. loopback/restricted interface), still run gateway unicast! */
        if (!mcast_ok) { close(fd); fd = -1; }
        puts("DISCOVER");
        fflush(stdout);
        if (gateway_ip && gateway_ip[0]) {
            probe_gateway_unicast(gateway_ip, gw_port);
        }
    }
    while (ok && !stopped && now() < deadline) {
        struct pollfd f[] = {{fd, POLLIN, 0}, {listener, POLLIN, 0}, {unicast, POLLIN, 0}};
        if (poll(f, 3, 100) <= 0) continue;
        struct sockaddr_in a;
        char body[LIMIT + 1], fp[129], proto[8], alias[32], model[24];
        Conn c = {-1, NULL};
        if (f[1].revents & POLLIN) {
            c.fd = accept_from(listener, &a);
            if (c.fd < 0) continue;
            Headers h;
            char *path = request(&c, &h);
            if (!path || strcmp(path, "POST " API "register") || h.len < 1 ||
                !exact(&c, body, (size_t)h.len, false) || memchr(body, 0, (size_t)h.len)) {
                if (path) reject(&c, 400);
                drop(&c);
                continue;
            }
            body[h.len] = 0;
        } else {
            socklen_t n = sizeof a;
            int rfd = (f[2].revents & POLLIN) ? unicast : fd;
            if (rfd < 0) continue;
            ssize_t r = recvfrom(rfd, body, LIMIT, MSG_TRUNC, (void *)&a, &n);
            if (r < 1 || r > LIMIT || memchr(body, 0, (size_t)r)) continue;
            body[r] = 0;
        }
        int p = identity_full(body, fp, proto, alias, sizeof alias, model, sizeof model,
                              false, 53317, "http");
        if (p > 0 && strcmp(fp, fingerprint)) {
            printf("FOUND %s %d %s %s %s %s\n", inet_ntoa(a.sin_addr), p, proto, fp, alias, model);
            fflush(stdout);
            if (c.fd >= 0) reply(&c, 200, "application/json", info);
        } else if (c.fd >= 0) {
            reject(&c, 400);
        }
        drop(&c);
    }
    if (unicast >= 0) close(unicast);
    if (fd >= 0) close(fd);
    return ok;
}

static bool push(SendSource *s) {
    char body[1280], out[LIMIT + 1], route[768], sid[257], token[257], fp[129], proto[8];
    if (!post("register", info, NULL, out) ||
        identity_full(out, fp, proto, NULL, 0, NULL, 0, true, remote, pin_cert ? "https" : "http") != remote ||
        strcmp(proto, pin_cert ? "https" : "http"))
        return false;
    if (stopped || now() >= deadline || !s->check(s) ||
        !FIT(body, "{\"info\":%s,\"files\":%s}", info, files) ||
        !post("prepare-upload", body, NULL, out))
        return false;
    Json j;
    if (!parse(&j, out) || !string_field(&j, -1, "sessionId", sid, sizeof sid)) return false;
    int i = field(&j, -1, "files");
    if (i >= 0 && *j.a[i].v == '{' && string_field(&j, i, fid, token, sizeof token) &&
        FIT(route, "upload?sessionId=%s&fileId=%s&token=%s", sid, fid, token) && s->check(s) &&
        post(route, "", s, out))
        return true;
    stopped = 0;
    deadline = now() + 1500;
    if (FIT(route, "cancel?sessionId=%s", sid))
        fprintf(stderr, "cancel=%s\n", post(route, "", NULL, out) ? "ack" : "unconfirmed");
    return false;
}

static int usage(void) {
    fputs("konestra-sendd web|push|discover --bind IPv4 [--port N] [--ttl 1..600] [--idle 1..60]\n"
          "  web --http-lan [--pin] [--token HEX] [--peer IPv4] [--qr] [--portal [--portal-port N] [--dns-port N]]\n"
          "  push --peer IPv4 [--remote N] (--http-lan | --cert-sha256 HEX)\n"
          "  discover --http-lan [--gateway IPv4] [--gw-port N]\n"
          "  web/push require --file PATH or --pipe NAME --size BYTES\n", stderr);
    return 2;
}

int main(int argc, char **argv) {
    if (argc < 2) return usage();
    bool browser = !strcmp(argv[1], "web"), sender = !strcmp(argv[1], "push");
    bool scan = !strcmp(argv[1], "discover"), http = false, pin = false, qr = false;
    const char *file = NULL, *name = NULL;
    long long size = 0;
    int ttl = 90;
    for (int i = 2; i < argc; i++) {
        const char *k = argv[i];
        if (!strcmp(k, "--http-lan")) http = true;
        else if (!strcmp(k, "--pin")) pin = true;
        else if (!strcmp(k, "--qr")) qr = true;
        else if (!strcmp(k, "--portal")) portal_mode = true;
        else {
            if (++i >= argc) return usage();
            const char *v = argv[i];
            if (!strcmp(k, "--bind")) ip = v;
            else if (!strcmp(k, "--peer")) peer = v;
            else if (!strcmp(k, "--file")) file = v;
            else if (!strcmp(k, "--pipe")) name = v;
            else if (!strcmp(k, "--size")) size = decimal(v, 9007199254740991LL);
            else if (!strcmp(k, "--ttl")) ttl = (int)decimal(v, 600);
            else if (!strcmp(k, "--idle")) idle = (int)decimal(v, 60);
            else if (!strcmp(k, "--port")) port = (int)decimal(v, 65535);
            else if (!strcmp(k, "--remote")) remote = (int)decimal(v, 65535);
            else if (!strcmp(k, "--cert-sha256")) pin_cert = v;
            else if (!strcmp(k, "--token")) url_token = v;
            else if (!strcmp(k, "--gateway")) gateway_ip = v;
            else if (!strcmp(k, "--gw-port")) gw_port = (int)decimal(v, 65535);
            else if (!strcmp(k, "--portal-port")) portal_port = (int)decimal(v, 65535);
            else if (!strcmp(k, "--dns-port")) dns_port = (int)decimal(v, 65535);
            else if (!strcmp(k, "--replay-sock")) replay_sock = (int)decimal(v, 1024);
            else if (!strcmp(k, "--grace-ms")) grace_ms = decimal(v, 120000);
            else if (!strcmp(k, "--p2f-seq")) {
                long long sv = decimal(v, 2147483647LL);
                if (sv < 0) return usage();
                p2f_seq = (unsigned int)sv;
            }
            else if (!strcmp(k, "--p2f-queued")) p2f_queued = (int)decimal(v, 255);
            else if (!strcmp(k, "--p2f-sent")) p2f_sent = (int)decimal(v, 65535);
            else return usage();
        }
    }
    if ((!sender && !browser && !scan) || ttl < 1 || idle < 1 || remote < 1 || port < 1 ||
        gw_port < 1 || grace_ms < 100 || p2f_queued < 0 || p2f_sent < 0 ||
        http == (pin_cert != NULL) ||
        (pin_cert && (!sender || strlen(pin_cert) != 64 || strspn(pin_cert, "0123456789abcdefABCDEF") != 64)) ||
        (url_token && (!browser || strlen(url_token) < 6 || strlen(url_token) > 16 ||
                       strspn(url_token, "0123456789abcdefABCDEF") != strlen(url_token))) ||
        (browser && !pin && !peer && !url_token) || (sender && !peer) ||
        (!browser && (pin || qr || portal_mode)) ||
        (scan && (file || name || peer || size)) ||
        (!scan && ((!file == !name) || (file && size) || (name && size <= 0))))
        return usage();

    endpoint(ip, port);
    if (peer) endpoint(peer, remote);
    if (gateway_ip) endpoint(gateway_ip, gw_port);
    signal(SIGPIPE, SIG_IGN);
    struct sigaction action = {.sa_handler = stop_now};
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    deadline = now() + ttl * 1000LL;
    random_hex(fingerprint, 32);
    if (!FIT(info, "{\"alias\":\"Konestra Z5II\",\"version\":\"2.0\",\"deviceModel\":\"Z5II\","
             "\"deviceType\":\"headless\",\"fingerprint\":\"%s\",\"port\":%d,\"protocol\":\"http\","
             "\"download\":%s}", fingerprint, port, browser ? "true" : "false")) return 2;

    bool ok;
    if (scan) {
        ok = discover();
    } else {
        Local l;
        SendSource s;
        if (!open_local(&s, &l, file, name, (uint64_t)size)) return usage();
        random_hex(fid, 16);
        const char *ext = strrchr(s.name, '.');
        const char *mime = ext && (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg"))
                               ? "image/jpeg" : "application/octet-stream";
        if (!FIT(files, "{\"%s\":{\"id\":\"%s\",\"fileName\":\"%s\",\"size\":%llu,"
                 "\"fileType\":\"%s\",\"sha256\":null}}",
                 fid, fid, s.name, (unsigned long long)s.size, mime)) return 2;
        ok = sender ? push(&s) : web(&s, pin, qr);
        s.close(&s);
    }
    if (replay_sock >= 0) close(replay_sock);
    if (dns_fd >= 0) close(dns_fd);
    if (portal_listener >= 0) close(portal_listener);
    if (listener >= 0) close(listener);
    if (ctx) SSL_CTX_free(ctx);
    fprintf(stderr, "%s\n", !ok ? "aborted" : sender ? "receiver acknowledged" :
            browser ? "stream complete" : "discovery ended");
    return ok ? 0 : 1;
}
