#include <archive.h>
#include <archive_entry.h>
#include <emscripten.h>
#include <errno.h>
#include <locale.h>
#include <lzma.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INPUT_BYTES (64 * 1024)
#define MAX_SAFE_SIZE 9007199254740991.0

/* Added by libarchive-7z.patch. */
uint64_t onlinegal_7zip_work_before(struct archive *);
int onlinegal_7zip_lzma2(struct archive *, double *);

struct reader {
    struct archive *archive;
    struct archive_entry *entry;
    int64_t size;
    int64_t position;
    const void *block;
    size_t block_size;
    int64_t block_offset;
    double layout[4];
    unsigned char input[INPUT_BYTES];
};

EM_ASYNC_JS(int, fetch_range, (double offset, int length, unsigned char *destination), {
    try {
        return (await Module.readRange(offset, length, destination)) === length ? length : -1;
    } catch {
        return -1;
    }
});

static la_ssize_t read_range(struct archive *archive, void *context, const void **buffer)
{
    struct reader *r = context;
    int64_t remaining = r->size - r->position;
    int length = remaining < INPUT_BYTES ? (int)remaining : INPUT_BYTES;
    *buffer = r->input;
    if (length == 0)
        return 0;
    if (fetch_range((double)r->position, length, r->input) != length) {
        archive_set_error(archive, EIO, "archive source range read failed");
        return -1;
    }
    r->position += length;
    return length;
}

static la_int64_t seek_range(struct archive *archive, void *context, la_int64_t offset, int whence)
{
    struct reader *r = context;
    int64_t base;
    switch (whence) {
    case SEEK_SET: base = 0; break;
    case SEEK_CUR: base = r->position; break;
    case SEEK_END: base = r->size; break;
    default: base = -1; break;
    }
    if (base < 0 || offset < -base || offset > r->size - base) {
        archive_set_error(archive, EINVAL, "archive source seek out of bounds");
        return ARCHIVE_FATAL;
    }
    r->position = base + offset;
    return r->position;
}

static la_int64_t skip_range(struct archive *archive, void *context, la_int64_t requested)
{
    struct reader *r = context;
    int64_t remaining = r->size - r->position;
    (void)archive;
    if (requested < 0)
        return 0;
    if (requested > remaining)
        requested = remaining;
    r->position += requested;
    return requested;
}

EMSCRIPTEN_KEEPALIVE struct reader *sevenzip_new(double size)
{
    if (!(size >= 0 && size <= MAX_SAFE_SIZE) || (double)(int64_t)size != size)
        return NULL;
    struct reader *r = calloc(1, sizeof(*r));
    if (r == NULL)
        return NULL;
    r->size = (int64_t)size;
    /* libarchive converts the UTF-16LE paths through the active C locale. */
    setlocale(LC_CTYPE, "C.UTF-8");
    r->archive = archive_read_new();
    if (r->archive == NULL) {
        free(r);
        return NULL;
    }
    return r;
}

EMSCRIPTEN_KEEPALIVE int sevenzip_open(struct reader *r, int ignored)
{
    struct archive *a = r->archive;
    (void)ignored;
    int status = archive_read_support_filter_none(a);
    if (status == ARCHIVE_OK)
        status = archive_read_support_format_7zip(a);
    if (status == ARCHIVE_OK)
        status = archive_read_set_seek_callback(a, seek_range);
    if (status == ARCHIVE_OK)
        status = archive_read_open2(a, r, NULL, read_range, skip_range, NULL);
    return status;
}

EMSCRIPTEN_KEEPALIVE int sevenzip_next(struct reader *r)
{
    return archive_read_next_header(r->archive, &r->entry);
}

EMSCRIPTEN_KEEPALIVE const char *sevenzip_path(struct reader *r) { return archive_entry_pathname_utf8(r->entry); }
EMSCRIPTEN_KEEPALIVE double sevenzip_size(struct reader *r) { return (double)archive_entry_size(r->entry); }
EMSCRIPTEN_KEEPALIVE double sevenzip_work_before(struct reader *r) { return (double)onlinegal_7zip_work_before(r->archive); }
EMSCRIPTEN_KEEPALIVE const double *sevenzip_lzma2(struct reader *r)
{
    return onlinegal_7zip_lzma2(r->archive, r->layout) ? r->layout : NULL;
}

/* A worker owns one decoder. The caller supplies one complete LZMA2 packet
 * per step, starting at a dictionary reset. Output never spans packets. */
static lzma_stream raw = LZMA_STREAM_INIT;
static uint8_t packet[65536 + 6];
static uint8_t unpacked[1 << 21];

EMSCRIPTEN_KEEPALIVE uint8_t *sevenzip_begin(unsigned int prop)
{
    if (prop > 28) return NULL; /* 64 MiB */
    lzma_end(&raw);
    lzma_options_lzma options = {0};
    options.dict_size = (2U | (prop & 1U)) << (prop / 2 + 11);
    const lzma_filter filters[] = {
        { LZMA_FILTER_LZMA2, &options }, { LZMA_VLI_UNKNOWN, NULL }
    };
    return lzma_raw_decoder(&raw, filters) == LZMA_OK ? packet : NULL;
}

EMSCRIPTEN_KEEPALIVE const uint8_t *sevenzip_packet(unsigned int length, unsigned int expected)
{
    if (!length || length > sizeof(packet) || !expected || expected > sizeof(unpacked))
        return NULL;
    raw.next_in = packet;
    raw.avail_in = length;
    raw.next_out = unpacked;
    raw.avail_out = expected;
    if (lzma_code(&raw, LZMA_RUN) != LZMA_OK || raw.avail_in || raw.avail_out)
        return NULL;
    return unpacked;
}
EMSCRIPTEN_KEEPALIVE int sevenzip_type(struct reader *r) { return archive_entry_filetype(r->entry); }
EMSCRIPTEN_KEEPALIVE int sevenzip_link(struct reader *r)
{
    return archive_entry_filetype(r->entry) == AE_IFLNK ||
        archive_entry_symlink(r->entry) != NULL || archive_entry_hardlink(r->entry) != NULL;
}
EMSCRIPTEN_KEEPALIVE int sevenzip_encrypted(struct reader *r) { return archive_entry_is_encrypted(r->entry); }

EMSCRIPTEN_KEEPALIVE const char *sevenzip_error(struct reader *r)
{
    const char *error = archive_error_string(r->archive);
    if (error == NULL)
        return NULL;
    if (strstr(error, " is encrypted, ") || strstr(error, "Crypto codec not supported"))
        return "encrypted 7z archive is unsupported (password required)";
    if (strstr(error, "codec is unsupported") || strstr(error, "Unknown codec ID") ||
        strstr(error, "Unexpected codec ID") || strstr(error, "Unsupported filter") ||
        strstr(error, "Unsupported form of BCJ2") || strstr(error, "encoded with many filters"))
        return "unsupported 7z compression method or filter";
    return error;
}

EMSCRIPTEN_KEEPALIVE int sevenzip_block(struct reader *r)
{
    return archive_read_data_block(r->archive, &r->block, &r->block_size, &r->block_offset);
}

EMSCRIPTEN_KEEPALIVE const void *sevenzip_block_pointer(struct reader *r) { return r->block; }
EMSCRIPTEN_KEEPALIVE size_t sevenzip_block_size(struct reader *r) { return r->block_size; }
EMSCRIPTEN_KEEPALIVE double sevenzip_block_offset(struct reader *r) { return (double)r->block_offset; }

EMSCRIPTEN_KEEPALIVE void sevenzip_free(struct reader *r)
{
    archive_read_free(r->archive);
    free(r);
}
