/*
 * Run in a POSIX shell with Emscripten 4.0.23 activated. Set PROBE_DIR to
 * this file's directory and OUT to a directory outside the checkout.
 *
 * curl -fsSLO https://www.libarchive.org/downloads/libarchive-3.8.5.tar.xz
 * echo 'd68068e74beee3a0ec0dd04aee9037d5757fcc651591a6dcf1b6d542fb15a703  libarchive-3.8.5.tar.xz' | sha256sum -c
 * tar -xf libarchive-3.8.5.tar.xz
 * cd libarchive-3.8.5
 * emconfigure ./configure --host=wasm32-unknown-emscripten \
 *   --disable-shared --enable-static --disable-bsdtar --disable-bsdcpio \
 *   --disable-bsdcat --disable-bsdunzip --disable-acl --disable-xattr \
 *   --without-zlib --without-bz2lib --without-libb2 --without-iconv \
 *   --without-lz4 --without-zstd --without-lzma --without-openssl \
 *   --without-xml2 --without-expat CFLAGS='-O2'
 * emmake make -j4 libarchive.la
 * mkdir -p "$OUT"
 * emcc -O2 -Ilibarchive "$PROBE_DIR/rar-probe.c" .libs/libarchive.a \
 *   -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=worker -sALLOW_MEMORY_GROWTH \
 *   -sINITIAL_MEMORY=16777216 -sMAXIMUM_MEMORY=134217728 \
 *   -sEXPORTED_RUNTIME_METHODS=HEAPU8,UTF8ToString \
 *   -o "$OUT/rar-probe.mjs"
 *
 * See libarchive 3.8.5's COPYING for BSD terms and per-file notices.
 */
#include <archive.h>
#include <archive_entry.h>
#include <emscripten.h>
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define READ_SIZE (64 * 1024)

struct probe {
    struct archive *archive;
    struct archive_entry *entry;
    const void *block;
    size_t block_size;
    int64_t block_offset;
    int64_t length;
    int64_t position;
    unsigned char input[READ_SIZE];
};

EM_JS(int, read_source, (double offset, int length, void *destination), {
    return Module.probeRead(HEAPU8, offset, length, destination);
});

EM_JS(void, move_source, (int skip, double offset, double delta, int whence), {
    Module.probeMove(skip, offset, delta, whence);
});

static la_ssize_t read_callback(struct archive *archive, void *client, const void **buffer)
{
    struct probe *p = client;
    int64_t remaining = p->length - p->position;
    int length = remaining < READ_SIZE ? (int)remaining : READ_SIZE;
    *buffer = p->input;
    if (length == 0)
        return 0;
    if (read_source((double)p->position, length, p->input) != length) {
        archive_set_error(archive, EIO, "Byte source read failed");
        return -1;
    }
    p->position += length;
    return length;
}

static la_int64_t seek_callback(struct archive *archive, void *client, la_int64_t offset, int whence)
{
    struct probe *p = client;
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? p->position : p->length;
    if ((whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) ||
        offset < -base || offset > p->length - base) {
        archive_set_error(archive, EINVAL, "Byte source seek out of bounds");
        return ARCHIVE_FATAL;
    }
    p->position = base + offset;
    move_source(0, (double)p->position, (double)offset, whence);
    return p->position;
}

static la_int64_t skip_callback(struct archive *archive, void *client, la_int64_t bytes)
{
    struct probe *p = client;
    int64_t remaining = p->length - p->position;
    (void)archive;
    if (bytes > remaining)
        bytes = remaining;
    p->position += bytes;
    move_source(1, (double)p->position, (double)bytes, SEEK_CUR);
    return bytes;
}

EMSCRIPTEN_KEEPALIVE struct probe *probe_new(double length)
{
    struct probe *p = calloc(1, sizeof(*p));
    if (p == NULL)
        return NULL;
    p->length = (int64_t)length;
    p->archive = archive_read_new();
    if (p->archive == NULL) {
        free(p);
        return NULL;
    }
    return p;
}

EMSCRIPTEN_KEEPALIVE int probe_open(struct probe *p)
{
    struct archive *a = p->archive;
    int status = archive_read_support_filter_none(a);
    if (status == ARCHIVE_OK)
        status = archive_read_support_format_rar(a);
    if (status == ARCHIVE_OK)
        status = archive_read_support_format_rar5(a);
    if (status == ARCHIVE_OK)
        status = archive_read_set_seek_callback(a, seek_callback);
    if (status == ARCHIVE_OK)
        status = archive_read_open2(a, p, NULL, read_callback, skip_callback, NULL);
    return status;
}

EMSCRIPTEN_KEEPALIVE int probe_next(struct probe *p)
{
    return archive_read_next_header(p->archive, &p->entry);
}

EMSCRIPTEN_KEEPALIVE const char *probe_path(struct probe *p)
{
    return archive_entry_pathname(p->entry);
}

EMSCRIPTEN_KEEPALIVE double probe_size(struct probe *p)
{
    return (double)archive_entry_size(p->entry);
}

EMSCRIPTEN_KEEPALIVE int probe_block(struct probe *p)
{
    return archive_read_data_block(p->archive, &p->block, &p->block_size, &p->block_offset);
}

EMSCRIPTEN_KEEPALIVE const void *probe_block_pointer(struct probe *p) { return p->block; }
EMSCRIPTEN_KEEPALIVE size_t probe_block_size(struct probe *p) { return p->block_size; }
EMSCRIPTEN_KEEPALIVE double probe_block_offset(struct probe *p) { return (double)p->block_offset; }
EMSCRIPTEN_KEEPALIVE const char *probe_error(struct probe *p) { return archive_error_string(p->archive); }
EMSCRIPTEN_KEEPALIVE const char *probe_version(void) { return archive_version_string(); }
EMSCRIPTEN_KEEPALIVE size_t probe_allocated(void) { return mallinfo().uordblks; }

EMSCRIPTEN_KEEPALIVE double probe_seek_entry(struct probe *p, double offset)
{
    return (double)archive_seek_data(p->archive, (int64_t)offset, SEEK_SET);
}

EMSCRIPTEN_KEEPALIVE void probe_free(struct probe *p)
{
    archive_read_free(p->archive);
    free(p);
}
