# Clean-room Phase 1 konestra-sendd Makefile (host ASan/UBSan + Z5II arm64 camera ABI)
CC = gcc-13
CROSS = aarch64-linux-gnu-
FLAGS = -std=c11 -Wall -Wextra -Werror -fstack-protector-strong -Wl,-z,relro,-z,now
DEPS = sendd.c source.h json.h qr.h tls.h dns_portal.h Makefile
OUT_DIR ?= ../../build/wireless

.PHONY: all host-san arm64 clean
all: host-san arm64

host-san: $(DEPS)
	mkdir -p $(OUT_DIR)
	$(CC) $(FLAGS) -g -O1 -no-pie -fsanitize=address,undefined -fno-omit-frame-pointer sendd.c -o $(OUT_DIR)/konestra-sendd-san -lssl -lcrypto

SSL = TLS_client_method SSL_CTX_new SSL_CTX_free SSL_new SSL_set_fd SSL_connect SSL_read SSL_write SSL_get_error SSL_free SSL_get_peer_certificate SSL_CTX_ctrl
CRYPTO = X509_free X509_digest EVP_sha256
arm64: $(DEPS) abi.c
	@set -eu; mkdir -p $(OUT_DIR); work=$$(mktemp -d "$${TMPDIR:-/tmp}"/sendd_imp.XXXXXX); \
	trap 'rm -f "$$work/ssl" "$$work/crypto"; rmdir "$$work"' EXIT; \
	for lib in ssl crypto; do \
	  if [ "$$lib" = ssl ]; then names='$(SSL)'; else names='$(CRYPTO)'; fi; \
	  printf '.globl %s\n.type %s, %%function\n%s:\n' $$(for n in $$names; do echo $$n $$n $$n; done) | \
	    $(CROSS)gcc -nostdlib -shared -Wl,-soname,lib$$lib.so.1.1 -x assembler - -o "$$work/$$lib"; \
	done; \
	$(CROSS)gcc $(FLAGS) -Os -mcpu=cortex-a53 -mno-outline-atomics -DCAMERA_ABI -Wl,--wrap=__libc_start_main sendd.c abi.c "$$work/ssl" "$$work/crypto" -o $(OUT_DIR)/konestra-sendd-arm64; \
	$(CROSS)strip --strip-all $(OUT_DIR)/konestra-sendd-arm64
