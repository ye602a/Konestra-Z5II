/* Clean-room RFC 1035 Minimal Captive Portal UDP:53 DNS Responder (~110 lines).
 * Answers every QTYPE=A (1) / QCLASS=IN (1) query with the camera SoftAP IPv4
 * (e.g. 192.168.42.1, TTL=5 s) and answers QTYPE=AAAA (28) / HTTPS (65) / others
 * with empty NOERROR (ANCOUNT=0) so phones immediately probe IPv4 HTTP :80.
 */
#ifndef DNS_PORTAL_H
#define DNS_PORTAL_H

#include <arpa/inet.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Build a minimal RFC 1035 DNS reply for `req[0..req_len-1]` into `resp[0..cap-1]`.
 * Returns reply length in bytes (>0), or 0 if packet is malformed / not a standard query.
 */
static inline size_t dns_portal_build_reply(const uint8_t *req, size_t req_len,
                                            uint32_t ap_ip_net_order,
                                            uint8_t *resp, size_t cap) {
    if (!req || !resp || req_len < 12u || req_len > 512u || cap < 512u) return 0;

    /* Must be a standard query (QR=0, OPCODE=0) with QDCOUNT >= 1 */
    uint16_t flags = (uint16_t)(((uint16_t)req[2] << 8) | req[3]);
    uint16_t qdcount = (uint16_t)(((uint16_t)req[4] << 8) | req[5]);
    if ((flags & 0xF800u) != 0u || qdcount == 0u) return 0;

    /* Walk QNAME labels safely (RFC 1035: labels <= 63 B, total <= 255 B, no compression in query) */
    size_t pos = 12u;
    size_t labels = 0;
    while (pos < req_len) {
        uint8_t llen = req[pos++];
        if (llen == 0u) break;
        if ((llen & 0xC0u) != 0u || llen > 63u || pos + llen > req_len || ++labels > 127u)
            return 0;
        pos += llen;
    }
    if (pos + 4u > req_len) return 0;

    uint16_t qtype  = (uint16_t)(((uint16_t)req[pos] << 8) | req[pos + 1u]);
    uint16_t qclass = (uint16_t)(((uint16_t)req[pos + 2u] << 8) | req[pos + 3u]);
    size_t q_end = pos + 4u;
    if (q_end + 16u > cap) return 0;

    /* Copy ID + question verbatim */
    memcpy(resp, req, q_end);
    /* Flags: QR=1 (0x8000), AA=1 (0x0400), preserve RD (0x0100), RCODE=0 (NOERROR) */
    uint16_t rflags = (uint16_t)(0x8400u | (flags & 0x0100u));
    resp[2] = (uint8_t)(rflags >> 8);
    resp[3] = (uint8_t)(rflags & 0xFFu);
    resp[4] = 0u; resp[5] = 1u;   /* QDCOUNT = 1 */
    resp[8] = 0u; resp[9] = 0u;   /* NSCOUNT = 0 */
    resp[10] = 0u; resp[11] = 0u; /* ARCOUNT = 0 */

    bool want_a = (qtype == 1u /* A */) && (qclass == 1u /* IN */ || qclass == 255u /* ANY */);
    if (!want_a) {
        /* AAAA (28), HTTPS (65), SVCB (64), etc. -> empty NOERROR (ANCOUNT=0) */
        resp[6] = 0u; resp[7] = 0u;
        return q_end;
    }

    resp[6] = 0u; resp[7] = 1u; /* ANCOUNT = 1 */
    uint8_t *a = resp + q_end;
    a[0] = 0xC0u; a[1] = 0x0Cu; /* NAME pointer to offset 12 (QNAME) */
    a[2] = 0x00u; a[3] = 0x01u; /* TYPE = A (1) */
    a[4] = 0x00u; a[5] = 0x01u; /* CLASS = IN (1) */
    a[6] = 0x00u; a[7] = 0x00u; a[8] = 0x00u; a[9] = 0x05u; /* TTL = 5 s */
    a[10] = 0x00u; a[11] = 0x04u; /* RDLENGTH = 4 */
    memcpy(a + 12, &ap_ip_net_order, 4u);
    return q_end + 16u;
}

#endif /* DNS_PORTAL_H */
