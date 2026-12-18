CC ?= gcc
PREFIX ?= /usr
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -D_GNU_SOURCE -Wall -Wextra -I. -Ivendor/miniz -Ivendor/xz
CFLAGS += -Ivendor/mbedtls/include -Ivendor/mbedtls/library
LDFLAGS ?=

.DEFAULT_GOAL := all

MBEDTLS_SRC := $(wildcard vendor/mbedtls/library/*.c)
MBEDTLS_OBJS := $(MBEDTLS_SRC:.c=.o)

VENDOR_XZ := vendor/xz/xz_crc32.c vendor/xz/xz_crc64.c \
             vendor/xz/xz_dec_bcj.c vendor/xz/xz_dec_lzma2.c \
             vendor/xz/xz_dec_stream.c
VENDOR_MINIZ := vendor/miniz/miniz.c vendor/miniz/miniz_tinfl.c vendor/miniz/miniz_tdef.c
VENDOR := $(VENDOR_XZ) $(VENDOR_MINIZ)

OBJS := main.o ui.o sha256.o xz_sha256.o decomp.o fetch.o tls.o recipe.o db.o archive.o build.o
OBJS += $(VENDOR:.c=.o) $(MBEDTLS_OBJS)

# Header changes must rebuild the C files that include them. Without this,
# bumping THIGH_VERSION in thigh.h leaves a stale binary behind.
$(OBJS): thigh.h tls.h

all: thigh

thigh: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

vendor/miniz/miniz.o: vendor/miniz/miniz.c
	$(CC) $(CFLAGS) -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES -c -o $@ $<

vendor/mbedtls/library/%.o: vendor/mbedtls/library/%.c
	$(CC) $(CFLAGS) -w -c -o $@ $<

install: thigh
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp thigh $(DESTDIR)$(PREFIX)/bin/thigh

test: thigh
	bash tests/run.sh

clean:
	rm -f $(OBJS) thigh

.PHONY: all clean install test
