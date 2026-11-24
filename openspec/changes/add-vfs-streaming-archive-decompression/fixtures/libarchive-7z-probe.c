#include <archive.h>
#include <archive_entry.h>
#include <emscripten.h>
#include <errno.h>
#include <lzma.h>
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
    la_int64_t block_offset;
    la_int64_t length;
    la_int64_t position;
    unsigned char input[READ_SIZE];
};

EM_ASYNC_JS(int, read_source, (double offset, int length, void *destination), {
    return await Module.probeRead(offset, length, destination);
});

EM_JS(void, move_source, (int skip, double offset), {
    Module.probeMove(skip, offset);
});

static la_ssize_t read_callback(struct archive *a, void *client, const void **buffer)
{
    struct probe *p = client;
    la_int64_t remaining = p->length - p->position;
    int length = remaining < READ_SIZE ? (int)remaining : READ_SIZE;
    *buffer = p->input;
    if (length && read_source((double)p->position, length, p->input) != length) {
        archive_set_error(a, EIO, "Byte source read failed");
        return -1;
    }
    p->position += length;
    return length;
}

static la_int64_t seek_callback(struct archive *a, void *client, la_int64_t offset, int whence)
{
    struct probe *p = client;
    la_int64_t base;
    switch (whence) {
    case SEEK_SET: base = 0; break;
    case SEEK_CUR: base = p->position; break;
    case SEEK_END: base = p->length; break;
    default: base = -1; break;
    }
    if (base < 0 || offset < -base || offset > p->length - base) {
        archive_set_error(a, EINVAL, "Byte source seek out of bounds");
        return ARCHIVE_FATAL;
    }
    p->position = base + offset;
    move_source(0, (double)p->position);
    return p->position;
}

static la_int64_t skip_callback(struct archive *a, void *client, la_int64_t bytes)
{
    struct probe *p = client;
    la_int64_t remaining = p->length - p->position;
    (void)a;
    if (bytes <= 0)
        return 0;
    if (bytes > remaining)
        bytes = remaining;
    p->position += bytes;
    move_source(1, (double)p->position);
    return bytes;
}

EMSCRIPTEN_KEEPALIVE struct probe *probe_new(double length)
{
    struct probe *p = calloc(1, sizeof(*p));
    if (p == NULL)
        return NULL;
    p->length = (la_int64_t)length;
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
        status = archive_read_support_format_7zip(a);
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

EMSCRIPTEN_KEEPALIVE int probe_block(struct probe *p)
{
    return archive_read_data_block(p->archive, &p->block, &p->block_size, &p->block_offset);
}

EMSCRIPTEN_KEEPALIVE const char *probe_path(struct probe *p) { return archive_entry_pathname_utf8(p->entry); }
EMSCRIPTEN_KEEPALIVE double probe_size(struct probe *p) { return (double)archive_entry_size(p->entry); }
EMSCRIPTEN_KEEPALIVE const void *probe_block_pointer(struct probe *p) { return p->block; }
EMSCRIPTEN_KEEPALIVE size_t probe_block_size(struct probe *p) { return p->block_size; }
EMSCRIPTEN_KEEPALIVE double probe_block_offset(struct probe *p) { return (double)p->block_offset; }
EMSCRIPTEN_KEEPALIVE const char *probe_error(struct probe *p) { return archive_error_string(p->archive); }
EMSCRIPTEN_KEEPALIVE const char *probe_version(void) { return archive_version_string(); }
EMSCRIPTEN_KEEPALIVE const char *probe_lzma_version(void) { return lzma_version_string(); }
EMSCRIPTEN_KEEPALIVE size_t probe_allocated(void) { return mallinfo().uordblks; }

EMSCRIPTEN_KEEPALIVE int probe_free(struct probe *p)
{
    int status = archive_read_free(p->archive);
    free(p);
    return status;
}
