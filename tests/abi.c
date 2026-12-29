/* Execute the upstream parsers against the actual cross-compiled files on x86_64. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fenestra_core_port.h"
#include "fenestra_boot_control.h"
#include "fenestra_module.h"
#include "fenestra_services.h"
#include "fenestra_sha256.h"
#include "bindings.h"

_Static_assert(sizeof(void *) == 8, "LP64 host required");
_Static_assert(FX_BOOT_LOADER_ABI == 3 && FX_CORE_PORT_ABI == 3, "boot ABI");
_Static_assert(FX_SERVICE_ABI == 1 && FX_MODULE_ENTRY_SERVICES == 1, "portable ABI");
_Static_assert(sizeof(FxCardPayloadBoot) == 144 && offsetof(FxCardPayloadBoot, ddr_min) == 128, "boot bounds");
_Static_assert(sizeof(FxCorePort) == 144 && offsetof(FxCorePort, services) == 136, "Port services");
static const uint8_t app[32] = Z5_EG, expected[32] = Z5_CORE_ABI;
static const uint8_t hello_hash[32] = Z5_HELLO_DIGEST, poc_hash[32] = Z5_FK_DIGEST;
static _Alignas(4096) uint8_t image[262144];

static uint8_t *read_all(const char *path, uint32_t *n) {
    FILE *f = fopen(path, "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    long bytes = ftell(f);
    assert(bytes >= 128 && bytes < FX_CARD_READ_MAX);
    *n = (uint32_t)bytes;
    rewind(f);
    uint8_t *b = malloc(*n);
    assert(b && fread(b, 1, *n, f) == *n);
    assert(!fclose(f));
    return b;
}
static void core(const char *path) {
    uint32_t n;
    uint8_t *b = read_all(path, &n);
    FxCardPayloadHeader head;
    FxCardPieHeader pie;
    assert(fx_card_payload_parse(b, n, FX_CARD_PIE_MAX_BYTES, &head) == FX_OK);
    assert(head.flags & FX_CARD_PAYLOAD_FLAG_PIE);
    assert(fx_card_pie_parse(b, n, &head, &pie) == FX_OK);
    assert(pie.rx_bytes % 4096 == 0 && head.entry_offset < pie.rx_bytes);
    b[n-1] ^= 1;
    assert(fx_card_payload_parse(b, n, FX_CARD_PIE_MAX_BYTES, &head) != FX_OK);
    free(b);
}
static void port(const char *path) {
    uint32_t n;
    uint8_t digest[32], other[32] = {0};
    uint8_t *b = read_all(path, &n);
    fx_core_port_abi_digest(digest);
    assert(!memcmp(expected, digest, 32));
    assert(fx_core_port_validate(b, n, app, digest) == FX_OK);
    assert(fx_core_port_validate(b, n, other, digest) != FX_OK);
    assert(fx_core_port_validate(b, n, app, other) != FX_OK);
    assert(fx_core_port_validate(b, n-1, app, digest) != FX_OK);
    FxCorePort *p = (FxCorePort *)b;
    assert(p->core_import_count && p->reloc_count >= 4);
    p->services = p->rx_bytes;
    p->crc32 = fx_core_port_crc32(b, n);
    assert(fx_core_port_validate(b, n, app, digest) != FX_OK);
    free(b);
}
static void module(const char *path, const uint8_t *pin, uint32_t caps) {
    uint32_t n;
    uint8_t sha[32];
    FxModule m;
    uint8_t *b = read_all(path, &n);
    fx_sha256(b, n, sha);
    if (pin) assert(!memcmp(sha, pin, 32));
    assert(!memcmp(b + 24, fx_module_portable_identity, 32));
    assert(fx_module_prepare(b, n, sha, app, caps, image, sizeof(image), &m) == FX_OK);
    assert(m.prepared && m.entry_abi == 1 && m.required_capabilities == caps);
    assert(m.bytes > m.entry_offset && m.bytes <= (pin ? 65536 : sizeof(image)));
    assert(fx_module_prepare(b, n, sha, app, 0, image, sizeof(image), &m) == FX_CAPABILITY);
    assert(fx_module_prepare(b, n, sha, app, caps, image, 128, &m) != FX_OK);
    b[n-1] ^= 1;
    assert(fx_module_prepare(b, n, sha, app, caps, image, sizeof(image), &m) == FX_INTEGRITY);
    free(b);
}
int main(int argc, char **argv) {
    assert(argc == 6);
    core(argv[1]);
    port(argv[2]);
    module(argv[3], hello_hash, FX_SDK_MENU);
#ifdef Z5_V050
    module(argv[4], 0, 0x310000);
#else
    module(argv[4], 0, 0x370000);
#endif
    module(argv[5], poc_hash, FX_SDK_QUERY | FX_SDK_FILES | FX_SDK_BINDING);
#ifdef Z5_V050
    puts("PASS  FNB3/FPI1, Port v3 + 14-word ABI, slim hello/demo and separate FK reference");
#else
    puts("PASS  FNB3/FPI1, Port v3 + 14-word ABI, hello/demo/PoC portable WLM and rejection cases");
#endif
    return 0;
}
